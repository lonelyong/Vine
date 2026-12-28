#include <gtest/gtest.h>

#include <cstdint>
#include <utility>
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
#include <vine/graphics/Tool.hpp>
#include <vine/graphics/Topology.hpp>

namespace
{

using vn::sptr;
using vn::math::Vec2i;
using vn::math::Vec3d;

/**
 * @brief Builds a two-triangle quad spanning [x0, x1] x [y0, y1] in the z = @p z plane, counter-clockwise from +z.
 *
 * The first triangle is the region y < x seen from +z, so a ray through a point like (0.6, 0.4) reports ordinal 0 -
 * which is what makes "which triangle did the pick report" a checkable answer.
 *
 * @param x0   Left edge.
 * @param x1   Right edge.
 * @param y0   Bottom edge.
 * @param y1   Top edge.
 * @param name Name assigned to the geometry (the tests identify the hit by it).
 * @param z    Depth the quad stands at.
 * @return Geometry reading indexed positions, one triangle draw.
 */
sptr<vn::graphics::Geometry> makeQuad(double x0, double x1, double y0, double y1, const vn::String& name, float z = 0.0F)
{
    const auto f = [](double value) { return static_cast<float>(value); };
    std::vector<float> positions{
        f(x0), f(y0), z, // 0
        f(x1), f(y0), z, // 1
        f(x0), f(y1), z, // 2
        f(x1), f(y1), z, // 3
    };
    std::vector<std::uint32_t> indices{ 0U, 1U, 3U, 0U, 3U, 2U };

    auto geometry = vn::make_shared<vn::graphics::Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));

    auto arena = vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices));
    vn::graphics::Primitive primitive;
    primitive.topology = vn::graphics::Topology::Triangles;
    primitive.indices  = vn::graphics::Primitive::IndexSpan::whole(std::move(arena));
    geometry->addPrimitive(std::move(primitive));

    geometry->setName(name);
    geometry->bumpRevision();
    return geometry;
}

/**
 * @brief Builds a large planar triangle grid at @p origin on the z plane, to drive the lazy draw-tree threshold.
 *
 * @param cells    Grid cells per side; two triangles per cell.
 * @param origin_x Left edge of the grid.
 * @param origin_y Bottom edge of the grid.
 * @param size     Grid extent along both axes.
 * @param z        Plane depth.
 * @param name     Geometry name.
 * @return Geometry reading the indexed grid.
 */
sptr<vn::graphics::Geometry> makeGrid(int cells, double origin_x, double origin_y, double size, float z,
                                      const vn::String& name)
{
    std::vector<float> positions;
    positions.reserve(static_cast<std::size_t>((cells + 1) * (cells + 1) * 3));
    for (int row = 0; row <= cells; ++row) {
        for (int column = 0; column <= cells; ++column) {
            positions.push_back(static_cast<float>(origin_x + size * static_cast<double>(column) / cells));
            positions.push_back(static_cast<float>(origin_y + size * static_cast<double>(row) / cells));
            positions.push_back(z);
        }
    }
    std::vector<std::uint32_t> indices;
    indices.reserve(static_cast<std::size_t>(cells * cells * 6));
    const auto vertex = [cells](int column, int row) {
        return static_cast<std::uint32_t>(row * (cells + 1) + column);
    };
    for (int row = 0; row < cells; ++row) {
        for (int column = 0; column < cells; ++column) {
            const std::uint32_t a = vertex(column, row);
            const std::uint32_t b = vertex(column + 1, row);
            const std::uint32_t c = vertex(column + 1, row + 1);
            const std::uint32_t d = vertex(column, row + 1);
            indices.insert(indices.end(), { a, b, c, a, c, d });
        }
    }

    auto geometry = vn::make_shared<vn::graphics::Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));
    vn::graphics::Primitive primitive;
    primitive.topology = vn::graphics::Topology::Triangles;
    primitive.indices  = vn::graphics::Primitive::IndexSpan::whole(
      vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices)));
    geometry->setPrimitive(0u, std::move(primitive));
    geometry->setName(name);
    geometry->bumpRevision();
    return geometry;
}

/**
 * @brief Builds a perspective camera looking down at a point of the z = 0 plane from @p distance above it.
 *
 * @param target World point the picture is centred on.
 * @param distance Eye height above the plane (the picture keeps the same shape for every distance).
 * @return Camera looking straight down at @p target.
 */
sptr<vn::graphics::Camera> makeCamera(const Vec3d& target, double distance = 5.0)
{
    auto camera = vn::make_shared<vn::graphics::Camera>();
    camera->lookAt(Vec3d(target.x, target.y, distance), target, Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(45.0, 0.1, 100.0);
    camera->setAspect(1.0);
    return camera;
}

/**
 * @brief A ToolContext that states ONLY the four facts: its picker is the base class's derivation (`Tool.hpp`).
 */
class FactsOnlyContext final : public vn::graphics::ToolContext {
  public:
    FactsOnlyContext(vn::rptr<vn::graphics::Camera> camera, vn::rptr<vn::graphics::Scene> scene, Vec2i extent,
                     vn::graphics::CameraSnapshot presented) noexcept
      : camera_(camera)
      , scene_(scene)
      , extent_(extent)
      , presented_(presented)
    {}

  public:
    vn::rptr<vn::graphics::Camera> camera() const override
    {
        return camera_;
    }

    vn::rptr<vn::graphics::Scene> scene() const override
    {
        return scene_;
    }

    Vec2i pixelExtent() const override
    {
        return extent_;
    }

    const vn::graphics::CameraSnapshot& presentedCamera() const override
    {
        return presented_;
    }

  private:
    vn::rptr<vn::graphics::Camera> camera_;
    vn::rptr<vn::graphics::Scene>  scene_;
    Vec2i                             extent_;
    vn::graphics::CameraSnapshot      presented_;
};

/// The pixel whose sample is the picture's centre, for an @p width x @p height picture.
constexpr double centreX(int width)
{
    return static_cast<double>(width) / 2.0 - 0.5;
}

constexpr double centreY(int height)
{
    return static_cast<double>(height) / 2.0 - 0.5;
}

/**
 * @brief A Group whose placement calls are counted, to witness that a pruned subtree is never entered.
 *
 * @details
 * - `localTransformMatrix()` is the one virtual call the scene walk makes on a node before testing its cached bounds;
 *   a pruned subtree must not reach its child's call. Its own transform is a pure translation, so the subtree box
 *   stays a valid world frame.
 */
class CountingGroup final : public vn::graphics::Group
{
  public:
    vn::math::Mat4d transform{};
    mutable std::uint64_t matrix_calls{ 0 };

  public:
    vn::math::Mat4d localTransformMatrix() const override
    {
        ++matrix_calls;
        return transform;
    }
};

} // namespace

// A pick is one ray through the pixel's centre, and the element it reports is the one the picture shows there - the
// geometry AND the triangle ordinal the ray query already names.
TEST(PickerTest, APickHitsTheTriangleUnderThePixel)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    root->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"quad"));

    // The camera is centred on an interior point of the first triangle (y < x), not on the shared diagonal.
    auto camera = makeCamera(Vec3d(0.6, 0.4, 0.0));

    const vn::graphics::Picker picker(camera.get(), &scene, Vec2i(800, 600));
    const vn::graphics::RayIntersectionResult hit = picker.pick(centreX(800), centreY(600));

    ASSERT_TRUE(hit.hit);
    ASSERT_NE(hit.geometry, nullptr);
    EXPECT_EQ(hit.geometry->name(), u8"quad");
    EXPECT_EQ(hit.triangleIndex, 0U) << "the ray samples the pixel centre, which lies in the first triangle";
}

// A pick rejects a large draw by its cached world-space box before preparing that draw's lazy triangle tree: opening a
// large model builds no tree, and a pick elsewhere must not build the trees of every chunk the ray misses.
TEST(PickerTest, APickBoundsRejectsALargeDrawBeforeBuildingItsTree)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);

    auto near = makeQuad(0.0, 1.0, 0.0, 1.0, u8"near");
    auto far  = makeGrid(17, 100.0, 0.0, 1.0, 0.0f, u8"far");
    ASSERT_GE(far->triangleCount(0u), 512u);
    root->addChild(near);
    root->addChild(far);

    const vn::geom::spatial::Rayd near_ray(vn::math::Point3d(0.5, 0.5, 5.0), vn::math::Vec3d(0.0, 0.0, -1.0));
    const vn::graphics::RayIntersectionResult near_hit = vn::graphics::RayIntersection::intersectScene(near_ray, &scene);
    ASSERT_TRUE(near_hit.hit);
    EXPECT_EQ(near_hit.geometry, near);
    EXPECT_FALSE(far->hasBvh(0u)) << "a ray that misses the large draw's box must not prepare its tree";
    EXPECT_EQ(far->triangleTestCount(), 0u);

    const vn::geom::spatial::Rayd far_ray(vn::math::Point3d(100.5, 0.5, 5.0), vn::math::Vec3d(0.0, 0.0, -1.0));
    const vn::graphics::RayIntersectionResult far_hit = vn::graphics::RayIntersection::intersectScene(far_ray, &scene);
    ASSERT_TRUE(far_hit.hit);
    EXPECT_EQ(far_hit.geometry, far);
    EXPECT_TRUE(far->hasBvh(0u)) << "the first ray that reaches the large draw prepares its tree lazily";
}

// A pick uses the cached subtree box as a hierarchical reject: a branch whose box the ray misses is never entered,
// so a large assembly does not pay a leaf walk (or a parent-chain worldMatrix() per leaf) for branches off the ray.
TEST(PickerTest, APickPrunesASubtreeWhoseCachedBoxMissesTheRay)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    root->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"near"));

    auto far = vn::make_shared<CountingGroup>();
    far->transform = vn::math::translate(100.0, 0.0, 0.0);
    auto inner = vn::make_shared<CountingGroup>();
    inner->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"far"));
    far->addChild(inner);
    root->addChild(far);

    ASSERT_TRUE(far->subtreeBounds().has_value()) << "warm the cached boxes before measuring the walk";
    inner->matrix_calls = 0;

    const vn::geom::spatial::Rayd near_ray(vn::math::Point3d(0.5, 0.5, 5.0), vn::math::Vec3d(0.0, 0.0, -1.0));
    const vn::graphics::RayIntersectionResult near_hit = vn::graphics::RayIntersection::intersectScene(near_ray, &scene);
    ASSERT_TRUE(near_hit.hit);
    EXPECT_EQ(near_hit.geometry->name(), u8"near");
    EXPECT_EQ(inner->matrix_calls, 0u) << "the missing far subtree box stops the walk before its child";

    const vn::geom::spatial::Rayd far_ray(vn::math::Point3d(100.5, 0.5, 5.0), vn::math::Vec3d(0.0, 0.0, -1.0));
    const vn::graphics::RayIntersectionResult far_hit = vn::graphics::RayIntersection::intersectScene(far_ray, &scene);
    ASSERT_TRUE(far_hit.hit);
    EXPECT_EQ(far_hit.geometry->name(), u8"far");
    EXPECT_GT(inner->matrix_calls, 0u) << "a ray through the subtree still visits it";
}

// The traversal accumulates child_world = parent_world * localTransform top-down; nested transforms must agree with
// the leaf's worldMatrix() and place the hit in world space. Translation outside rotation is non-commuting, so a
// reversed multiplication order places the quad elsewhere and fails the hit.
TEST(PickerTest, APickAccumulatesNestedTransforms)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    auto translate = vn::make_shared<vn::graphics::MatrixTransform>();
    translate->setMatrix(vn::math::translate(2.0, 3.0, 0.0));
    auto rotate = vn::make_shared<vn::graphics::MatrixTransform>();
    rotate->setMatrix(vn::math::rotate(vn::math::Vec3d(0.0, 0.0, 1.0), vn::math::PI_HALF));
    translate->addChild(rotate);
    auto quad = makeQuad(0.0, 1.0, 0.0, 1.0, u8"nested");
    rotate->addChild(quad);
    root->addChild(translate);

    // Local (0.6, 0.4) rotates to (-0.4, 0.6), then translates to (1.6, 3.6).
    auto camera = makeCamera(Vec3d(1.6, 3.6, 0.0));
    const vn::graphics::RayIntersectionResult hit =
      vn::graphics::Picker(camera.get(), &scene, Vec2i(800, 600)).pick(centreX(800), centreY(600));
    ASSERT_TRUE(hit.hit);
    EXPECT_EQ(hit.geometry, quad);
    EXPECT_EQ(hit.triangleIndex, 0U);
    EXPECT_NEAR(hit.point.x, 1.6, 1e-6);
    EXPECT_NEAR(hit.point.y, 3.6, 1e-6);
    EXPECT_NEAR(hit.point.z, 0.0, 1e-6);
    EXPECT_NEAR(hit.normal.z, 1.0, 1e-6);
}

// The layer mask is the CALLER's: the framework adds no bits, so a tool can exclude its own highlight overlay and the
// same pixel then hits what the overlay covers.
TEST(PickerTest, TheMaskExcludesTheOverlay)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    root->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"base"));

    auto state = vn::make_shared<vn::graphics::StateNode>();
    state->setLayers(1U << 3); // the overlay's own layer, exactly like the product view's highlight
    state->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"overlay", 0.5F));
    root->addChild(state);

    auto camera = makeCamera(Vec3d(0.6, 0.4, 0.0));

    const vn::graphics::Picker everything(camera.get(), &scene, Vec2i(800, 600));
    const vn::graphics::RayIntersectionResult front = everything.pick(centreX(800), centreY(600));
    ASSERT_TRUE(front.hit);
    EXPECT_EQ(front.geometry->name(), u8"overlay") << "the overlay is in front of the base";

    const vn::graphics::Picker without_overlay(camera.get(), &scene, Vec2i(800, 600));
    const vn::graphics::RayIntersectionResult behind =
        without_overlay.pick(centreX(800), centreY(600), vn::graphics::kAllLayers & ~(1U << 3));
    ASSERT_TRUE(behind.hit);
    EXPECT_EQ(behind.geometry->name(), u8"base") << "the caller's mask is used verbatim";
}

// The extent is the unit the pointer's coordinates are in: doubling both (a 2x picture, a 2x pixel) is the same pick.
// This is the rule that keeps a pick and the camera answering about one picture on any device pixel ratio.
TEST(PickerTest, ThePixelExtentIsTheEventsOwnUnit)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    root->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"quad"));

    auto camera = makeCamera(Vec3d(0.6, 0.4, 0.0));

    const vn::graphics::RayIntersectionResult at_1x = vn::graphics::Picker(camera.get(), &scene, Vec2i(800, 600)).pick(centreX(800), centreY(600));
    const vn::graphics::RayIntersectionResult at_2x = vn::graphics::Picker(camera.get(), &scene, Vec2i(1600, 1200)).pick(centreX(1600), centreY(1200));

    ASSERT_TRUE(at_1x.hit);
    ASSERT_TRUE(at_2x.hit);
    EXPECT_EQ(at_2x.geometry->name(), at_1x.geometry->name());
    EXPECT_EQ(at_2x.triangleIndex, at_1x.triangleIndex);
    EXPECT_NEAR(at_2x.point.x, at_1x.point.x, 1e-9);
    EXPECT_NEAR(at_2x.point.y, at_1x.point.y, 1e-9);
}

// A pick aims at the picture the user is LOOKING AT: the presented snapshot decides, even when the live camera has
// moved on (design graphics-threading.md N17). Here the two cameras look at different halves of the scene.
TEST(PickerTest, APickUsesThePresentedPicture)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    root->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"left"));
    root->addChild(makeQuad(2.0, 3.0, 0.0, 1.0, u8"right"));

    auto live    = makeCamera(Vec3d(0.6, 0.4, 0.0)); // the camera has moved on: it now frames the left quad
    auto picture = makeCamera(Vec3d(2.6, 0.4, 0.0)); // the picture on screen framed the right quad

    const vn::graphics::Picker aimed(live.get(), &scene, Vec2i(800, 600), vn::graphics::CameraSnapshot::of(*picture));
    const vn::graphics::RayIntersectionResult hit = aimed.pick(centreX(800), centreY(600));
    ASSERT_TRUE(hit.hit);
    EXPECT_EQ(hit.geometry->name(), u8"right") << "the presented picture wins over the live camera";

    // ... and the same pixel against the live camera answers the other quad, which is the defect this prevents.
    const vn::graphics::RayIntersectionResult live_hit = vn::graphics::Picker(live.get(), &scene, Vec2i(800, 600)).pick(centreX(800), centreY(600));
    ASSERT_TRUE(live_hit.hit);
    EXPECT_EQ(live_hit.geometry->name(), u8"left");
}

// The picker is DERIVED from a context's four facts, not implemented beside them: a context that states only those
// four aims with the presented picture and the extent it names, because the base class builds the one picker.
TEST(PickerTest, AContextDerivesItsPickerFromTheFourFacts)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    root->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"left"));
    root->addChild(makeQuad(2.0, 3.0, 0.0, 1.0, u8"right"));

    auto live    = makeCamera(Vec3d(0.6, 0.4, 0.0)); // the camera has moved on: it frames the left quad
    auto picture = makeCamera(Vec3d(2.6, 0.4, 0.0)); // the picture on screen framed the right quad

    const FactsOnlyContext context(live.get(), &scene, Vec2i(800, 600), vn::graphics::CameraSnapshot::of(*picture));
    const vn::graphics::RayIntersectionResult hit = context.picker().pick(centreX(800), centreY(600));

    ASSERT_TRUE(hit.hit);
    EXPECT_EQ(hit.geometry->name(), u8"right")
      << "the base derives the picker, presented picture and extent included";
}

// A dead input answers a miss: an extent nobody announced (a view that was never sized) has no pixel to ask about.
TEST(PickerTest, AnUnsizedPicturePicksNothing)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    root->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"quad"));

    auto camera = makeCamera(Vec3d(0.6, 0.4, 0.0));

    const vn::graphics::Picker unsized(camera.get(), &scene, Vec2i(0, 0));
    EXPECT_FALSE(unsized.pick(0.0, 0.0).hit);
}

/**
 * @brief Builds an indexed line-list geometry from explicit positions and index pairs.
 *
 * @param positions Interleaved xyz scalars.
 * @param indices   Segment index pairs.
 * @param name      Geometry name.
 * @return Line geometry with one `Topology::Lines` primitive.
 */
sptr<vn::graphics::Geometry> makeLines(std::vector<float> positions, std::vector<std::uint32_t> indices, const vn::String& name)
{
    auto geometry = vn::make_shared<vn::graphics::Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));
    auto arena = vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices));
    vn::graphics::Primitive primitive;
    primitive.topology = vn::graphics::Topology::Lines;
    primitive.indices  = vn::graphics::Primitive::IndexSpan::whole(std::move(arena));
    geometry->setPrimitive(0u, std::move(primitive));
    geometry->setName(name);
    return geometry;
}

// A line pick reports the segment ordinal through its own result channel and applies the screen-space tolerance.
TEST(PickerTest, ALinePickReturnsTheSegmentOrdinalWithinPixelTolerance)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    auto lines = makeLines({ 0.0f, 0.0f, 0.0f, 0.4f, 0.0f, 0.0f, 0.6f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f }, { 0u, 1u, 2u, 3u }, u8"segments");
    root->addChild(lines);

    auto camera = makeCamera(Vec3d(0.75, 0.0, 0.0), 5.0);

    const vn::graphics::Picker picker(camera.get(), &scene, Vec2i(800, 800));
    const vn::graphics::LineIntersectionResult exact = picker.pickLine(centreX(800), centreY(800), 0.0);
    ASSERT_TRUE(exact.hit);
    EXPECT_EQ(exact.geometry, lines);
    EXPECT_EQ(exact.primitiveIndex, 0u);
    EXPECT_EQ(exact.segmentIndex, 1u) << "the second pair is the segment under the centre";
    EXPECT_NEAR(exact.point.x, 0.75, 1e-6);

    // Two pixels off the line misses with zero tolerance and hits with the product's pixel radius.
    const double off_y = centreY(800) - 2.0;
    EXPECT_FALSE(picker.pickLine(centreX(800), off_y, 0.0).hit);
    const vn::graphics::LineIntersectionResult tolerant = picker.pickLine(centreX(800), off_y, 4.0);
    ASSERT_TRUE(tolerant.hit);
    EXPECT_EQ(tolerant.segmentIndex, 1u);

    // Hidden geometry is not picked, exactly as the triangle query.
    root->setVisible(false);
    EXPECT_FALSE(picker.pickLine(centreX(800), centreY(800), 4.0).hit);
}

TEST(PickerTest, ALinePickHonorsConformalAndNonUniformPlacements)
{
    auto lines = makeLines({ -0.5f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f }, { 0u, 1u }, u8"local");

    // Uniform scale + rotation + translation: local x in [-0.5, 0.5] becomes world y in [0, 2] at x = 2, z = 5.
    const vn::math::Mat4d conformal = vn::math::translate(2.0, 1.0, 5.0) *
                                         vn::math::rotate(vn::math::Vec3d(0.0, 0.0, 1.0), vn::math::PI_HALF) *
                                         vn::math::scale(2.0);
    const vn::graphics::LinePickTolerance tolerance{ 0.0, 0.05 };
    const vn::geom::spatial::Rayd          ray(vn::math::Point3d(2.0, 1.0, 10.0),
                                                vn::math::Vec3d(0.0, 0.0, -1.0));
    const vn::graphics::LineIntersectionResult conformal_hit =
      vn::graphics::RayIntersection::intersectLine(ray, lines, conformal, tolerance);
    ASSERT_TRUE(conformal_hit.hit);
    EXPECT_EQ(conformal_hit.segmentIndex, 0u);
    EXPECT_NEAR(conformal_hit.point.x, 2.0, 1e-6);
    EXPECT_NEAR(conformal_hit.point.y, 1.0, 1e-6);
    EXPECT_NEAR(conformal_hit.point.z, 5.0, 1e-6);
    EXPECT_NEAR(conformal_hit.distance, 5.0, 1e-6);

    // Exactly on the tolerance boundary of the conformal path, and outside it.
    const vn::geom::spatial::Rayd near_ray(vn::math::Point3d(2.04, 1.0, 10.0),
                                           vn::math::Vec3d(0.0, 0.0, -1.0));
    EXPECT_TRUE(vn::graphics::RayIntersection::intersectLine(near_ray, lines, conformal, tolerance).hit);
    const vn::geom::spatial::Rayd far_ray(vn::math::Point3d(2.1, 1.0, 10.0),
                                          vn::math::Vec3d(0.0, 0.0, -1.0));
    EXPECT_FALSE(vn::graphics::RayIntersection::intersectLine(far_ray, lines, conformal, tolerance).hit);

    // Non-uniform scale uses the exact world-space fallback and still reports the same point/ordinal.
    const vn::math::Mat4d stretched =
      vn::math::translate(0.0, 2.0, 0.0) * vn::math::scale(3.0, 1.0, 1.0);
    const vn::geom::spatial::Rayd stretched_ray(vn::math::Point3d(0.75, 2.0, 10.0),
                                                vn::math::Vec3d(0.0, 0.0, -1.0));
    const vn::graphics::LineIntersectionResult stretched_hit =
      vn::graphics::RayIntersection::intersectLine(stretched_ray, lines, stretched, tolerance);
    ASSERT_TRUE(stretched_hit.hit);
    EXPECT_NEAR(stretched_hit.point.x, 0.75, 1e-6);
    EXPECT_NEAR(stretched_hit.point.y, 2.0, 1e-6);
    EXPECT_NEAR(stretched_hit.distance, 10.0, 1e-6);

    // A singular placement has no volume to intersect, matching the triangle query's contract.
    const vn::math::Mat4d singular = vn::math::scale(0.0, 1.0, 1.0);
    EXPECT_FALSE(vn::graphics::RayIntersection::intersectLine(ray, lines, singular, tolerance).hit);
}

TEST(PickerTest, ALinePickSupportsLineStripsAndIgnoresTrianglePrimitives)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);

    auto strip = vn::make_shared<vn::graphics::Geometry>();
    strip->setPositions(vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0f, 0.0f, 0.0f, 0.4f, 0.0f, 0.0f, 0.8f, 0.0f, 0.0f }));
    vn::graphics::Primitive strip_primitive;
    strip_primitive.topology = vn::graphics::Topology::LineStrip;
    strip->setPrimitive(0u, std::move(strip_primitive));
    root->addChild(strip);
    root->addChild(makeQuad(0.0, 1.0, 0.0, 1.0, u8"triangle_quad"));

    auto camera = makeCamera(Vec3d(0.6, 0.0, 0.0), 5.0);
    const vn::graphics::Picker picker(camera.get(), &scene, Vec2i(800, 800));
    const vn::graphics::LineIntersectionResult hit = picker.pickLine(centreX(800), centreY(800), 2.0);
    ASSERT_TRUE(hit.hit);
    EXPECT_EQ(hit.geometry, strip);
    EXPECT_EQ(hit.segmentIndex, 1u);
}

// The line walk has the same hierarchical reject: a far branch whose cached box misses the ray is not entered, while
// the leaf's tolerance-aware slab reject still finds a segment near the pointer.
TEST(PickerTest, ALinePickPrunesASubtreeWhoseCachedBoxMissesTheTolerance)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    root->addChild(makeLines({ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f }, { 0u, 1u }, u8"near"));

    auto far = vn::make_shared<CountingGroup>();
    far->transform = vn::math::translate(100.0, 0.0, 0.0);
    auto inner = vn::make_shared<CountingGroup>();
    inner->addChild(makeLines({ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f }, { 0u, 1u }, u8"far"));
    far->addChild(inner);
    root->addChild(far);

    ASSERT_TRUE(far->subtreeBounds().has_value());
    inner->matrix_calls = 0;

    auto camera = makeCamera(Vec3d(0.5, 0.0, 0.0), 5.0);
    const vn::graphics::Picker picker(camera.get(), &scene, Vec2i(800, 800));
    const vn::graphics::LineIntersectionResult hit = picker.pickLine(centreX(800), centreY(800), 2.0);
    ASSERT_TRUE(hit.hit);
    EXPECT_EQ(hit.geometry->name(), u8"near");
    EXPECT_EQ(inner->matrix_calls, 0u) << "the far branch's box does not reach the tolerant ray";

    // The tolerance is real at the near geometry too: two pixels off the line still hits with radius 4.
    const double off_y = centreY(800) - 2.0;
    EXPECT_TRUE(picker.pickLine(centreX(800), off_y, 4.0).hit);
}
