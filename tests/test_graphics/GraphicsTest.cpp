#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/AutoTransform.hpp>
#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/CameraManipulator.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>

#include <vine/Buffer.hpp>
#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/geom/spatial/Ray.hpp>
#include <vine/graphics/AxesMarker.hpp>
#include <vine/graphics/AxisGizmo.hpp>
#include <vine/graphics/BackendAbi.hpp>
#include <vine/graphics/CameraMirror.hpp>
#include <vine/graphics/ChainPresets.hpp>
#include <vine/graphics/FpsOverlay.hpp>
#include <vine/graphics/FrameTable.hpp>
#include <vine/graphics/FrameUpdate.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/ImageRef.hpp>
#include <vine/graphics/InputRouter.hpp>
#include <vine/graphics/ResizeParticipant.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/LightRig.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/PositionAttitudeTransform.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/graphics/Topology.hpp>
#include <vine/imaging/Image.hpp>
#include <vine/imaging/PixelFormat.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/windowing/InputEvent.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "FrameExpand.hpp"
#include "PublicationStore.hpp"
#include "SceneRows.hpp"
#include "TestGeometryBuilders.hpp"
#include "PlanTestSupport.hpp"
#include "RenderPassExecute.hpp"

using namespace vn::graphics;
using vn::Color;
using vn::Colorf;
using vn::sptr;
using vn::String;

// The build identity this binary's backend factories declare: one definition per module (see
// VN_RENDER_BACKEND_ABI_VERSION). The registry checks it exactly as it checks a loaded plugin's, so a test that
// registers a factory goes through the same gate production does.
VN_DECLARE_RENDER_BACKEND_ABI()
using vn::geom::spatial::Aabbd;
using vn::geom::spatial::Aabbf;
using vn::imaging::Image;
using vn::imaging::PixelFormat;
using vn::math::Isometry3d;
using vn::math::Mat4d;
using vn::math::Point3d;
using vn::math::Quatd;
using vn::math::Vec2d;
using vn::math::Vec3d;
using vn::math::Vec3f;
using vn::test::setPrimitiveIndices;

namespace
{

/**
 * @brief Shape of the picture the tests' cameras draw into: a square strip.
 *
 * Camera no longer carries an aspect (the rectangle does - see Camera::projectionMatrix), so every call that
 * turns viewing into a picture has to state the shape of the picture it produces. The cameras built in this file
 * are used with a square strip unless a test says otherwise, which is the shape the expected numbers were
 * written against. A call whose camera is ORTHOGRAPHIC ignores it (an orthographic window is not a frustum to
 * fit, it is a rectangle in view space) and says so by naming this constant all the same.
 */
constexpr double kSceneAspect{ 1.0 };

/**
 * @brief Whether @p pass presents @p camera to the window: it draws through that camera and has no render target,
 * so it draws to the default framebuffer.
 *
 * This is the fact a presentation used to be INFERRED from (the removed RenderEngine::hasWindowPass, which asked
 * the engine whether any pass carried a camera and a null target). Which pass draws into which surface is now
 * declared on the surface (RenderArea) - these tests ask the pass they got, about the fact itself.
 *
 * @param pass   Pass to describe.
 * @param camera Camera it should draw through.
 * @return true when the pass draws through the camera to the window.
 */
bool drawsToWindow(const sptr<RenderPass>& pass, const sptr<Camera>& camera)
{
    return pass != nullptr && pass->isEnabled() && pass->camera() == camera && pass->renderTarget() == nullptr;
}

/**
 * @brief Builds a chain for @p view and adopts it: the two steps a host does for a view.
 *
 * A view no longer carries a recipe - a chain IS the recipe (see BuiltinPipeline::build and
 * SceneView::setChain) - so a test that wants "this view, drawn this way" states the options here and hands the
 * result over. The description is given the view's own camera and scene, which is what every caller in the app
 * does: the view owns both, the chain owns the passes.
 *
 * @param view    View the chain is built for; it adopts the result.
 * @param engine  Engine the passes are registered on.
 * @param options The build options (chain, mode, overlays; see BuiltinPipelineDesc).
 * @return The chain that was built and adopted; null when the build refused @p options.
 */
sptr<PassChain> buildFor(SceneView& view, const sptr<RenderEngine>& engine, const BuiltinPipelineDesc& options = {})
{
    BuiltinPipelineDesc desc                    = options;
    desc.camera                       = view.camera();
    desc.content                      = view.scene();
    sptr<PassChain> pipeline = BuiltinPipeline::build(engine, desc);
    if (pipeline != nullptr) {
        view.setChain(pipeline);
    }
    return pipeline;
}

/**
 * @brief Makes a source image that matches a texture's description.
 *
 * @param texture   Texture whose size, format and mip count the image is built to match.
 * @param mip_count Number of mip levels the image should have.
 * @return A new image matching the description.
 */
sptr<const Image> sourceImage(const Texture& texture, int mip_count)
{
    return vn::make_shared<Image>(texture.width(), texture.height(), texture.format(), mip_count);
}

/**
 * @brief Builds a unit triangle mesh in the XY plane.
 *
 * Vertices: (0,0,0), (1,0,0), (0,1,0).
 */
sptr<vn::models::TriangleMesh> makeUnitTriangle()
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    return mesh;
}

/**
 * @brief Converts a mesh to a geometry, asserting the conversion succeeded.
 *
 * Thin wrapper over the SDK converter so each test does not repeat the null
 * check; geometryFromShape() itself is covered directly by
 * GeometryTest.ConverterFillsBuffersFromTriangleMesh.
 *
 * @param mesh Source mesh.
 * @return New geometry holding the mesh's vertex data.
 */
sptr<Geometry> geometryOf(const vn::models::Mesh& mesh)
{
    auto geom = geometryFromShape(mesh);
    EXPECT_NE(geom.get(), nullptr);
    return geom;
}

/**
 * @brief Builds a triangle-list geometry of a @p side x @p side grid of quads in the z = 0 plane.
 *
 * The triangles are authored in row order, so a caller can name the ordinal a ray through a known cell must report.
 * It is hand-authored data (a positions channel plus an index span), not a mesh, which is exactly the drawing-side
 * stream the triangle-tree cache exists for.
 *
 * @param side Cells per axis; the draw holds `side * side * 2` triangles.
 * @return Geometry reading indexed positions, one triangle draw.
 */
sptr<Geometry> makeGridGeometry(std::size_t side)
{
    const std::size_t  row_length = side + 1u;
    std::vector<float> positions;
    positions.reserve(row_length * row_length * 3u);
    for (std::size_t row = 0; row < row_length; ++row) {
        for (std::size_t column = 0; column < row_length; ++column) {
            positions.push_back(static_cast<float>(column));
            positions.push_back(static_cast<float>(row));
            positions.push_back(0.0f);
        }
    }
    const auto                 vertex = [row_length](std::size_t row, std::size_t column) { return static_cast<std::uint32_t>(row * row_length + column); };
    std::vector<std::uint32_t> indices;
    indices.reserve(side * side * 6u);
    for (std::size_t row = 0; row < side; ++row) {
        for (std::size_t column = 0; column < side; ++column) {
            const std::uint32_t a = vertex(row, column);
            const std::uint32_t b = vertex(row, column + 1u);
            const std::uint32_t c = vertex(row + 1u, column);
            const std::uint32_t d = vertex(row + 1u, column + 1u);
            // Counter-clockwise seen from +z, the winding every picking test here relies on.
            indices.insert(indices.end(), { a, b, d });
            indices.insert(indices.end(), { a, d, c });
        }
    }

    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));
    auto arena = vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices));
    geometry->clearPrimitives();
    Primitive primitive;
    primitive.topology = Topology::Triangles;
    primitive.indices  = Primitive::IndexSpan::whole(std::move(arena));
    geometry->addPrimitive(std::move(primitive));
    return geometry;
}

/**
 * @brief Builds a node holding a single triangle at a world-space position.
 *
 * @param position World-space translation of the node.
 * @param material Material to apply to the geometry (may be null).
 * @param name     Name assigned to the geometry drawable.
 * @return Node with one triangle drawable.
 */
sptr<MatrixTransform> makeTriangleNode(const Vec3d& position, sptr<Material> material, const vn::String& name = {})
{
    auto node = vn::make_shared<MatrixTransform>();
    auto geom = geometryOf(*makeUnitTriangle());
    geom->setMaterial(std::move(material));
    geom->setName(name);
    node->setMatrix(vn::math::translate(position));
    node->addChild(geom);
    return node;
}

/**
 * @brief Builds a unit triangle in the XZ plane (normal +Y), translated to @p position.
 *
 * @param position World-space translation of the node.
 * @param material Material to apply to the geometry (may be null).
 * @param name     Name assigned to the geometry drawable.
 * @return Node with one triangle drawable facing +Y.
 */
sptr<MatrixTransform> makeTriangleNodeInXZ(const Vec3d& position, sptr<Material> material, const vn::String& name = {})
{
    auto node = vn::make_shared<MatrixTransform>();
    auto geom = geometryOf(*makeUnitTriangle());
    geom->setMaterial(std::move(material));
    geom->setName(name);
    node->setMatrix(vn::math::translate(position) * vn::math::rotate(Vec3d(1.0, 0.0, 0.0), -vn::math::PI_HALF));
    node->addChild(geom);
    return node;
}

/**
 * @brief Projects a world point to viewport pixels for a perspective camera.
 *
 * @param cam    Camera whose view and field of view are read.
 * @param point  World point to project.
 * @param width  Viewport width in pixels.
 * @param height Viewport height in pixels.
 * @return Pixel coordinates (x, y) with the origin at the top-left.
 */
std::pair<double, double> projectToPixels(const Camera& cam, const Vec3d& point, double width, double height)
{
    const Vec3d  eye      = cam.eye();
    const Vec3d  fwd      = (cam.target() - eye).normalized();
    const Vec3d  right    = fwd.cross(cam.up()).normalized();
    const Vec3d  up       = right.cross(fwd).normalized();
    const Vec3d  d        = point - eye;
    const double depth    = d.dot(fwd);
    const double tan_half = std::tan(*cam.fieldOfView() * vn::math::DEG_TO_RAD * 0.5);
    const double aspect   = cam.aspect();
    const double ndc_x    = d.dot(right) / (depth * tan_half * aspect);
    const double ndc_y    = d.dot(up) / (depth * tan_half);
    return { (ndc_x * 0.5 + 0.5) * width, (0.5 - ndc_y * 0.5) * height };
}

/**
 * @brief Sets an identity Group as the scene's single root.
 *
 * A scene renders exactly one root subtree; tests that need several
 * world-space top-level objects compose them as children of this root.
 *
 * @param scene Scene receiving the root.
 * @return The root Group (tests attach content to it).
 */
sptr<Group> setIdentityRoot(Scene& scene)
{
    auto root = vn::make_shared<Group>();
    scene.setRoot(root);
    return root;
}

} // namespace

// ============ Scene ============

TEST(SceneTest, RootSetClearAndFind)
{
    Scene scene;
    scene.setName(u8"test-scene");
    EXPECT_EQ(scene.name(), u8"test-scene");
    EXPECT_EQ(scene.root(), nullptr);

    auto root = vn::make_shared<Group>();
    auto node = vn::make_shared<Node>();
    node->setName(u8"node1");
    root->addChild(node);
    scene.setRoot(root);

    EXPECT_EQ(scene.root().get(), root.get());
    auto found = scene.findNode(u8"node1");
    EXPECT_EQ(found.get(), node.get());
    EXPECT_EQ(scene.findNode(u8"nope"), nullptr);

    scene.clear();
    EXPECT_EQ(scene.root(), nullptr);
    EXPECT_EQ(scene.findNode(u8"node1"), nullptr);
}

TEST(SceneTest, RootlessSceneIsEmpty)
{
    Scene scene;
    EXPECT_EQ(scene.root(), nullptr);
    EXPECT_EQ(scene.findNode(u8"anything"), nullptr);
    EXPECT_TRUE(scene.boundingBox().isEmpty());

    // Setting a null root leaves the scene empty.
    scene.setRoot(nullptr);
    EXPECT_EQ(scene.root(), nullptr);
}

TEST(SceneTest, BoundingBoxAggregates)
{
    Scene scene;
    auto  node = vn::make_shared<Group>();
    auto  geom = geometryOf(*makeUnitTriangle());
    node->addChild(geom);
    scene.setRoot(node);

    Aabbd box = scene.boundingBox();
    EXPECT_TRUE(box.isValid());
    EXPECT_NEAR(box.min().x, 0.0, 1e-9);
    EXPECT_NEAR(box.max().x, 1.0, 1e-9);
    EXPECT_NEAR(box.max().y, 1.0, 1e-9);
}

TEST(SceneTest, InvisibleNodeExcludedFromBoundingBox)
{
    Scene scene;
    auto  node = vn::make_shared<Group>();
    auto  geom = geometryOf(*makeUnitTriangle());
    node->addChild(geom);
    node->setVisible(false);
    scene.setRoot(node);

    Aabbd box = scene.boundingBox();
    EXPECT_TRUE(box.isEmpty());
}

TEST(SceneTest, HiddenSubtreeContributesNothingToTheSceneBox)
{
    // The scene box answers for what the scene would DRAW: a node hidden at ANY depth prunes its whole
    // subtree from the union (the collection walk's rule). The node-level query stays purely geometric.
    Scene scene;
    auto  root      = setIdentityRoot(scene);
    auto  near_geom = geometryOf(*makeUnitTriangle()); // 0..1 box at the origin

    auto far_group = vn::make_shared<Group>();
    auto far_place = vn::make_shared<MatrixTransform>();
    far_place->setMatrix(vn::math::translate(Vec3d(10.0, 0.0, 0.0)));
    far_place->addChild(geometryOf(*makeUnitTriangle())); // 10..11 box
    far_group->addChild(far_place);
    root->addChild(near_geom);
    root->addChild(far_group);

    Aabbd box = scene.boundingBox();
    ASSERT_TRUE(box.isValid());
    EXPECT_NEAR(box.max().x, 11.0, 1e-9) << "both subtrees are visible, so both are measured";

    // Hiding a MIDDLE-level group prunes the whole 10..11 subtree, not just the group's own box.
    far_group->setVisible(false);
    box = scene.boundingBox();
    ASSERT_TRUE(box.isValid());
    EXPECT_NEAR(box.max().x, 1.0, 1e-9) << "a hidden subtree contributes nothing";

    // The node-level query stays geometric: the hidden subtree still answers for itself.
    EXPECT_FALSE(far_group->boundingBox().isEmpty());

    // Hiding what is left answers an empty box, like a hidden scene or a hidden root.
    near_geom->setVisible(false);
    EXPECT_TRUE(scene.boundingBox().isEmpty());
}

TEST(SceneTest, TheSceneBoxFollowsTheLayerMask)
{
    // Scene::boundingBox(mask) measures what a pass drawing that mask would draw: the same selection the
    // collection applies (visible gate; the drawn node's resolved layers against the mask; a re-declaration
    // counts). The default kAllLayers keeps measuring everything visible.
    Scene scene;
    auto  root      = setIdentityRoot(scene);
    auto  near_geom = geometryOf(*makeUnitTriangle()); // 0..1 box at the origin

    auto far_group = vn::make_shared<Group>();
    far_group->setLayers(1u << 2); // everything below is a "caster" unless re-declared
    auto far_place = vn::make_shared<MatrixTransform>();
    far_place->setMatrix(vn::math::translate(Vec3d(30.0, 0.0, 0.0)));
    far_place->addChild(geometryOf(*makeUnitTriangle())); // 30..31 box
    far_group->addChild(far_place);

    auto override_place = vn::make_shared<MatrixTransform>();
    override_place->setMatrix(vn::math::translate(Vec3d(20.0, 0.0, 0.0)));
    auto override_geom = geometryOf(*makeUnitTriangle()); // 20..21 box
    override_geom->setLayers(kDefaultLayer);              // re-declared: not a caster
    override_place->addChild(override_geom);
    far_group->addChild(override_place);

    root->addChild(near_geom);
    root->addChild(far_group);

    // Default: everything visible is measured.
    EXPECT_NEAR(scene.boundingBox().max().x, 31.0, 1e-9);

    // The default layer measures the origin triangle and the re-declared one - the caster subtree is out.
    const Aabbd ordinary = scene.boundingBox(kDefaultLayer);
    ASSERT_TRUE(ordinary.isValid());
    EXPECT_NEAR(ordinary.min().x, 0.0, 1e-9);
    EXPECT_NEAR(ordinary.max().x, 21.0, 1e-9);

    // Only the caster layer: the far subtree, nothing else.
    const Aabbd casters = scene.boundingBox(1u << 2);
    ASSERT_TRUE(casters.isValid());
    EXPECT_NEAR(casters.min().x, 30.0, 1e-9);
    EXPECT_NEAR(casters.max().x, 31.0, 1e-9);

    // A mask nobody is in (and mask 0) answers empty - a legal query, not an error.
    EXPECT_TRUE(scene.boundingBox(1u << 5).isEmpty());
    EXPECT_TRUE(scene.boundingBox(0u).isEmpty());
}

TEST(SceneTest, TheSceneBoxFollowsLayerDeclarationAndStructureChanges)
{
    Scene scene;
    auto  root  = setIdentityRoot(scene);
    auto  group = vn::make_shared<Group>();
    auto     near = geometryOf(*makeUnitTriangle()); // 0..1 at the origin, default layer
    group->addChild(near);
    root->addChild(group);

    ASSERT_TRUE(scene.boundingBox().isValid());
    EXPECT_NEAR(scene.boundingBox().max().x, 1.0, 1e-9);

    // A declaration moves the subtree to layer 3: the default mask no longer measures it, that layer does.
    group->setLayers(1u << 3);
    EXPECT_FALSE(scene.boundingBox(kDefaultLayer).isValid());
    EXPECT_NEAR(scene.boundingBox(1u << 3).max().x, 1.0, 1e-9);

    // Clearing the declaration makes the subtree inherit the default layer again.
    group->clearLayers();
    EXPECT_NEAR(scene.boundingBox(kDefaultLayer).max().x, 1.0, 1e-9);

    // A child added below a declaring container inherits the declaration and joins its mask.
    group->setLayers(1u << 2);
    auto far = vn::make_shared<MatrixTransform>();
    far->setMatrix(vn::math::translate(Vec3d(10.0, 0.0, 0.0)));
    far->addChild(geometryOf(*makeUnitTriangle())); // 10..11
    group->addChild(far);
    ASSERT_TRUE(scene.boundingBox(1u << 2).isValid());
    EXPECT_NEAR(scene.boundingBox(1u << 2).max().x, 11.0, 1e-9);
    EXPECT_FALSE(scene.boundingBox(kDefaultLayer).isValid());
}

TEST(SceneTest, TheSceneBoxIsUnaffectedByNonLayerEditsButTracksVisibility)
{
    Scene scene;
    auto  root  = setIdentityRoot(scene);
    auto  group = vn::make_shared<Group>();
    auto  geom  = geometryOf(*makeUnitTriangle());
    group->addChild(geom);
    root->addChild(group);

    ASSERT_TRUE(scene.boundingBox().isValid());
    group->setOpacity(0.5F);
    EXPECT_NEAR(scene.boundingBox().max().x, 1.0, 1e-9);
    group->setVisible(false);
    EXPECT_TRUE(scene.boundingBox().isEmpty());
}

// ============ DrawItem collection / culling ============

/**
 * @brief Configures a camera at (0,0,5) looking at the origin.
 *
 * @param cam Camera to configure in place (avoids the deleted copy ctor).
 */
void setupLookAtCamera(Camera& cam)
{
    cam.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam.setPerspective(60.0, 0.1, 1000.0);
    // The shape the engine's own passes draw at (one camera, one picture shape): stated HERE, where the camera
    // is configured, because every consumer of the projection reads it off the camera.
    cam.setAspect(kSceneAspect);
}

/**
 * @brief Builds the collection-time view of a camera, optionally with a device-pixel viewport.
 *
 * @param camera   Camera stating projection / view / eye / up.
 * @param viewport Device-pixel rectangle (invalid by default, as a host collecting without a target).
 * @return The view value the collection and view-dependent nodes consume.
 */
View viewOf(const Camera& camera, const Viewport& viewport = Viewport{})
{
    View view;
    view.camera   = CameraSnapshot::of(camera);
    view.viewport = viewport;
    return view;
}

/**
 * @brief Resolves @p node's per-view placement for @p view, the way a bake and a select do it.
 *
 * @details
 * - Taking the value and resolving it is what every producer of a draw list does (see Node::viewPlacement /
 *   ViewPlacement): nothing here reads the node twice.
 *
 * @param node         The node whose placement is resolved.
 * @param parent_world The placement the node inherits.
 * @param view         The view being drawn.
 * @param world        Receives the node's world matrix when the answer is not None.
 * @return None when the node's placement is view-independent for this view.
 */
ViewDependence resolveView(const Node& node, const Mat4d& parent_world, const View& view, Mat4d& world)
{
    const auto placement = node.viewPlacement();
    if (placement == nullptr) {
        return ViewDependence::None;
    }
    return vn::graphics::localToWorldForView(*placement, parent_world, view, world);
}

TEST(SceneTest, AReplacedRootIsNeverServedFromThePreviousTablesEpoch)
{
    // The derived rows were validated against a counter the ROOT TREE owns, and two trees built by
    // the same builder reach the same number - so a scene that adopted a new root was served the previous tree's
    // rows: `publish()` answered `Unchanged` and the frame kept drawing the old content, through node pointers that
    // tree no longer owns. The table must name the root it describes.
    const auto build_tree = [](const vn::String& name) {
        auto root = vn::make_shared<Group>();
        auto tri  = makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, name);
        root->addChild(tri);
        return std::pair<sptr<Group>, NodeId>{ root, tri->children().front()->id() };
    };

    Scene scene;
    Camera cam;
    setupLookAtCamera(cam);

    auto [first, first_leaf] = build_tree(u8"first");
    scene.setRoot(first);
    ASSERT_TRUE(scene.publish().posted());
    const auto first_picture = scene.collectDrawItems(&cam);
    ASSERT_EQ(first_picture->size(), 1u);
    EXPECT_EQ(first_picture->front().node, first_leaf);
    const std::uint64_t first_epoch = first->contentEpoch();

    // The scene becomes the only holder of the old tree: a stale table would now read freed nodes, which is the
    // lifetime half of this finding.
    first = nullptr;

    auto [second, second_leaf] = build_tree(u8"second");
    scene.setRoot(second);
    EXPECT_EQ(second->contentEpoch(), first_epoch)
        << "the premise: one builder, one announcement count - the collision this case exists for";
    EXPECT_TRUE(scene.publish().posted()) << "a new tree is a new publication, not 'unchanged'";

    const auto second_picture = scene.collectDrawItems(&cam);
    ASSERT_EQ(second_picture->size(), 1u);
    EXPECT_EQ(second_picture->front().node, second_leaf) << "the picture must describe the root the scene has";
    EXPECT_NE(second_picture->front().node, first_leaf);
}

TEST(SceneTest, AClearedSceneDoesNotInheritItsOldTablesAnswer)
{
    // The variant that draws NOTHING ever after: `clear()` emptied the rows but the recorded epoch
    // stayed, so a root whose counter matched was served the EMPTY table - the new content never appeared, and every
    // `publish()` said `Unchanged`. The emptied table must be "not built", not "built and empty".
    const auto build_tree = [](const vn::String& name) {
        auto root = vn::make_shared<Group>();
        auto tri  = makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, name);
        root->addChild(tri);
        return std::pair<sptr<Group>, NodeId>{ root, tri->children().front()->id() };
    };

    Scene scene;
    Camera cam;
    setupLookAtCamera(cam);

    auto [first, first_leaf] = build_tree(u8"first");
    scene.setRoot(first);
    ASSERT_TRUE(scene.publish().posted());
    ASSERT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(scene.collectDrawItems(&cam)->front().node, first_leaf);
    const std::uint64_t first_epoch = first->contentEpoch();

    // Clearing and publishing is what a pane does between documents: the picture is empty, and that answer is posted.
    scene.clear();
    ASSERT_TRUE(scene.publish().posted());
    ASSERT_TRUE(scene.collectDrawItems(&cam)->empty());

    auto [second, second_leaf] = build_tree(u8"second");
    scene.setRoot(second);
    EXPECT_EQ(second->contentEpoch(), first_epoch) << "the premise, as above";
    EXPECT_TRUE(scene.publish().posted()) << "the cleared table must not answer for the next root";
    const auto picture = scene.collectDrawItems(&cam);
    ASSERT_EQ(picture->size(), 1u) << "the new content is drawn on the first collect after the swap";
    EXPECT_EQ(picture->front().node, second_leaf);
}

TEST(SceneTest, AnEditBatchAnswersThePublishedPictureWhateverTheBatchEdited)
{
    // The batch's promise - "the answer is the picture the batch started from" - was implemented as
    // "the cached publication", and a clear or a root swap inside the batch discarded that cache, so a mid-batch
    // query answered the half-edited tree. The answer is the PREVIOUS PUBLICATION: the value `publish()` reports.
    Scene scene;
    Camera cam;
    setupLookAtCamera(cam);
    auto root = setIdentityRoot(scene);
    auto tri  = makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"tri");
    root->addChild(tri);

    ASSERT_TRUE(scene.publish().posted());
    ASSERT_EQ(scene.collectDrawItems(&cam)->size(), 1u);

    scene.beginEdit();
    root->removeChild(tri.get()); // half a configuration
    EXPECT_EQ(scene.publish().status, ScenePublishStatus::InsideBatch);
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u)
        << "mid-batch the query answers the published picture, not the half-edited tree";

    scene.setRoot(nullptr); // the batch even empties the scene - the answer must not depend on the cache
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u) << "the batch holds even a root drop back";

    scene.endEdit();
    EXPECT_TRUE(scene.publish().posted());
    EXPECT_TRUE(scene.collectDrawItems(&cam)->empty()) << "and after the batch the edit lands, in one publication";
}

TEST(SceneTest, AReplacedLightListDoesNotReuseTheOldAnswer)
{
    // The light set was keyed by each light's (address, revision) and no list mutator ended
    // it. A removed light is freed by the same call, so the next light can land on its address - and a fresh light's
    // revision starts at 1, an EDIT COUNT two differently-configured lights can share. The list is the cache's input:
    // a list edit must end the answer.
    //
    // remove + add of the SAME pointer states the rule without depending on the allocator: the address and the
    // revision match by construction, so only "a list edit ends the cache" can make the answer a new value.
    Scene scene;
    auto  light = vn::make_shared<Light>();
    scene.addLight(light);

    const auto before = scene.lightSet();
    ASSERT_NE(before, nullptr);

    scene.removeLight(light.get());
    scene.addLight(light);
    const auto after = scene.lightSet();

    ASSERT_NE(after, nullptr);
    EXPECT_NE(after.get(), before.get())
        << "the list changed; a value derived from the list must not be handed out for the new one";
}

TEST(SceneTest, ReplacingTheLightingBuildsTheNewSet)
{
    // The product's replacement spelling: `setLighting` frees the old lights and builds fresh ones, and a fresh light's
    // revision starts at 1 - so a cache that survived the replacement could match a new light by address and number
    // and keep lighting the picture with the previous rig. The answer is a new set per replacement.
    Scene scene;
    scene.setLighting(LightRig::directionalFromView(Vec3d(0.0, 0.0, 1.0)));
    const auto first = scene.lightSet();
    ASSERT_NE(first, nullptr);

    scene.setLighting(LightRig::directionalFromView(Vec3d(0.0, 1.0, 0.0)));
    const auto second = scene.lightSet();
    ASSERT_NE(second, nullptr);

    EXPECT_NE(second.get(), first.get()) << "a replaced lighting is a new list, whatever the ids say";
    ASSERT_EQ(second->size(), 1u);
    EXPECT_EQ(second->values()[0].type, LightType::Directional);
    ASSERT_FALSE(scene.lights().empty());
    EXPECT_EQ(second->values()[0].id, scene.lights().front()->id());
    EXPECT_DOUBLE_EQ(second->values()[0].direction.y, 1.0) << "the scene is lit by the rig it now has";
}

TEST(DrawItemTest, AMirroredPlacementReversesTheAuthoredWinding)
{
    // graphics-scene.md 2.13: the front face is the AUTHORED one, so a placement that reflects has to be REPORTED and a
    // backend then states the other front face for that draw. This is the device-free half of the contract; the pixel
    // half is VkContentDrawTest.TheFragmentStageSeesTheSdksFrontFace (front and back, both cull directions) and
    // VkContentDrawTest.AMirroredPlacementIsLitAsItsUnmirroredTwin (a lit mirror image).
    DrawItem command;
    EXPECT_FALSE(command.reversesWinding()) << "the identity places the authored winding";

    command.model_matrix = vn::math::scale(Vec3d(2.0, 3.0, 4.0));
    EXPECT_FALSE(command.reversesWinding()) << "a positive scale keeps the orientation";

    command.model_matrix = vn::math::scale(Vec3d(-1.0, 1.0, 1.0));
    EXPECT_TRUE(command.reversesWinding()) << "a negative scale reverses the winding";

    command.model_matrix = vn::math::scale(Vec3d(-1.0, -1.0, 1.0));
    EXPECT_FALSE(command.reversesWinding()) << "two reflections are a rotation, not a mirror";

    command.model_matrix               = vn::math::scale(Vec3d(-1.0, 1.0, 1.0));
    command.model_matrix.element(0, 3) = 7.0;
    EXPECT_TRUE(command.reversesWinding()) << "a mirrored placement that also translates is still mirrored";
}

TEST(SceneTest, CollectCommandsSortsOpaqueFrontToBack)
{
    Scene scene;
    // Nearer triangle (z=-2) and farther triangle (z=-5).
    auto near_node = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"near");
    auto far_node  = makeTriangleNode(Vec3d(0, 0, -5), nullptr, u8"far");
    auto root      = setIdentityRoot(scene);
    root->addChild(far_node);
    root->addChild(near_node);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));

    ASSERT_EQ(commands.size(), 2u);
    EXPECT_EQ(commands[0].geometry->name(), u8"near");
    EXPECT_EQ(commands[1].geometry->name(), u8"far");
    EXPECT_FALSE(commands[0].isTransparent());
}

TEST(SceneTest, CollectCommandsSortsTransparentBackToFrontAfterOpaque)
{
    Scene scene;
    // Opaque far, transparent far, transparent near. Transparency is a leaf
    // MatrixTransform-opacity property, not a material one.
    auto opaque_far = makeTriangleNode(Vec3d(0, 0, -10), nullptr, u8"opaque-far");
    auto trans_far  = makeTriangleNode(Vec3d(0, 0, -6), nullptr, u8"trans-far");
    auto trans_near = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"trans-near");
    trans_far->setOpacity(0.5f);
    trans_near->setOpacity(0.5f);
    auto root = setIdentityRoot(scene);
    root->addChild(trans_near);
    root->addChild(opaque_far);
    root->addChild(trans_far);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));

    ASSERT_EQ(commands.size(), 3u);
    // Opaque batch first (regardless of depth).
    EXPECT_EQ(commands[0].geometry->name(), u8"opaque-far");
    EXPECT_FALSE(commands[0].isTransparent());
    // Transparent drawn back-to-front.
    EXPECT_EQ(commands[1].geometry->name(), u8"trans-far");
    EXPECT_TRUE(commands[1].isTransparent());
    EXPECT_EQ(commands[2].geometry->name(), u8"trans-near");
    EXPECT_TRUE(commands[2].isTransparent());
}

TEST(SceneTest, CollectCommandsCullsOutOfView)
{
    Scene scene;
    // A node far outside the frustum (behind the camera) must be culled.
    auto visible = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"visible");
    auto behind  = makeTriangleNode(Vec3d(0, 0, 100), nullptr, u8"behind");
    auto root    = setIdentityRoot(scene);
    root->addChild(behind);
    root->addChild(visible);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));

    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].geometry->name(), u8"visible");
}

TEST(SceneTest, CollectCommandsCullsOffToTheSide)
{
    Scene scene;
    // Far off to the side, outside the horizontal FOV.
    auto visible = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"visible");
    auto side    = makeTriangleNode(Vec3d(50, 0, -3), nullptr, u8"side");
    auto root    = setIdentityRoot(scene);
    root->addChild(side);
    root->addChild(visible);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));

    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].geometry->name(), u8"visible");
}

TEST(SceneTest, OneCameraInTwoRectanglesIsTwoPicturesAndTwoWalks)
{
    // The shape of the picture is the CALLER's (a camera holds none - see Camera), and it reaches the frustum: the
    // same camera culls what sits off to the side for a wide rectangle and drops it for a square one. A caller that
    // culls with a shape its picture does not have drops what the rectangle shows, which is the whole reason the
    // shape is an argument here.
    Scene scene;
    auto  root = setIdentityRoot(scene);
    root->addChild(makeTriangleNode(Vec3d(7, 0, -3), nullptr, u8"off-to-the-side"));

    Camera cam;
    setupLookAtCamera(cam); // eye (0,0,5), vertical fov 60: about +-4.6 wide at the object's distance

    scene.setContentFrame(1);
    const auto square = scene.collectDrawItems(&cam);
    EXPECT_TRUE(square->empty()) << "a square picture culls what sits off to the side";
    EXPECT_EQ(scene.contentCollectCount(), 1u);
    EXPECT_EQ(scene.contentCollectReuseCount(), 0u);

    // Changing the camera's SHAPE is changing the view (one camera, one picture shape): the projection encodes
    // it, so the memo cannot answer for one shape with another's walk.
    cam.setAspect(8.0 / 3.0);
    const auto wide = scene.collectDrawItems(&cam);
    ASSERT_EQ(wide->size(), 1u) << "a wide one through the same eye holds it";
    EXPECT_EQ(scene.contentCollectCount(), 2u) << "one walk per SHAPE the camera has been given";
    EXPECT_EQ(scene.contentCollectReuseCount(), 0u);

    // Asking again reuses each shape's own answer - and never the other's, because the shape is part of the view
    // the memo is keyed on.
    cam.setAspect(kSceneAspect);
    EXPECT_TRUE(scene.collectDrawItems(&cam)->empty()) << "the square shape's own answer";
    cam.setAspect(8.0 / 3.0);
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u) << "and the wide shape's";
    EXPECT_EQ(scene.contentCollectCount(), 2u) << "both shapes are remembered: still two walks";
    EXPECT_EQ(scene.contentCollectReuseCount(), 2u);
}

TEST(SceneTest, SettingAParentedNodeAsRootDetachesIt)
{
    // "Set this as my root" cannot mean "render this subtree at another tree's transform": a node that is still
    // a child of some Group is detached first, exactly like Group::addChild detaches from the old parent.
    Scene scene;
    auto  host = vn::make_shared<Group>();
    auto  node = vn::make_shared<Group>();
    host->addChild(node);
    ASSERT_EQ(node->parent(), host.get());
    ASSERT_EQ(host->children().size(), 1u);

    scene.setRoot(node);

    EXPECT_EQ(node->parent(), nullptr);
    EXPECT_TRUE(host->children().empty());
    EXPECT_EQ(scene.root().get(), node.get());
}

TEST(SceneTest, ARootAttachedElsewhereTakesTheSceneOutOfThePicture)
{
    // Two scenes may draw one subtree while it IS a root (both fold their own scene-level state). Attaching it
    // under another Group makes it not a root, so both scenes draw nothing - rather than drawing it at the other
    // tree's transform, and rather than serving the list memoised before the move.
    Scene first;
    Scene second;
    auto  root = setIdentityRoot(first);
    second.setRoot(root);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));

    Camera cam;
    setupLookAtCamera(cam);

    first.setContentFrame(1);
    second.setContentFrame(1);
    ASSERT_EQ(first.collectDrawItems(&cam)->size(), 1u);
    ASSERT_EQ(second.collectDrawItems(&cam)->size(), 1u);
    EXPECT_FALSE(first.boundingBox().isEmpty());

    auto host = vn::make_shared<Group>();
    host->addChild(root);
    ASSERT_NE(root->parent(), nullptr) << "the node is no longer a root";

    // The frame token advances, but even a surviving memo entry must not answer: the guard runs before the lookup.
    first.setContentFrame(2);
    second.setContentFrame(2);
    EXPECT_TRUE(first.collectDrawItems(&cam)->empty());
    EXPECT_TRUE(second.collectDrawItems(&cam)->empty());
    EXPECT_TRUE(first.boundingBox().isEmpty());
    EXPECT_TRUE(second.boundingBox().isEmpty());
}

TEST(SceneTest, CollectCommandsNullCameraYieldsEmpty)
{
    Scene scene;
    auto  node = makeTriangleNode(Vec3d(0, 0, -3), nullptr);
    scene.setRoot(node);

    auto commands = (*scene.collectDrawItems(nullptr));
    EXPECT_TRUE(commands.empty());
}

TEST(SceneTest, CollectCommandsHidesWholeScene)
{
    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    scene.setVisible(false);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    EXPECT_TRUE(commands.empty());
}

TEST(SceneTest, CollectCommandsHidesNode)
{
    Scene scene;
    auto  hidden = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"hidden");
    auto  shown  = makeTriangleNode(Vec3d(0, 0, -5), nullptr, u8"shown");
    hidden->setVisible(false);
    auto root = setIdentityRoot(scene);
    root->addChild(hidden);
    root->addChild(shown);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].geometry->name(), u8"shown");
}

TEST(SceneTest, CollectCommandsHidesDrawable)
{
    Scene scene;
    auto  node = vn::make_shared<MatrixTransform>();
    auto  g1   = geometryOf(*makeUnitTriangle());
    g1->setName(u8"g1");
    auto g2 = geometryOf(*makeUnitTriangle());
    g2->setName(u8"g2");
    g1->setVisible(false);
    node->addChild(g1);
    node->addChild(g2);
    node->setMatrix(vn::math::translate(Vec3d(0, 0, -3)));
    scene.setRoot(node);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].geometry->name(), u8"g2");
}

TEST(SceneTest, CollectCommandsEffectiveOpacity)
{
    Scene scene;
    auto  node = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri");
    scene.setRoot(node);
    scene.setOpacity(0.5f);
    node->setOpacity(0.5f);
    dynamic_cast<Geometry*>(node->children().front().get())->setOpacity(0.5f);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_NEAR(commands[0].opacity, 0.5f * 0.5f * 0.5f, 1e-5f);
    EXPECT_TRUE(commands[0].isTransparent());
}

TEST(SceneTest, CollectCommandsOpacityLeafAndNode)
{
    Scene scene;
    // Leaf geometry opacity x ancestor (MatrixTransform) opacity; no material
    // involvement.
    auto node = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri");
    node->setOpacity(0.5f);
    dynamic_cast<Geometry*>(node->children().front().get())->setOpacity(0.5f);
    scene.setRoot(node);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_NEAR(commands[0].opacity, 0.5f * 0.5f, 1e-5f);
    EXPECT_TRUE(commands[0].isTransparent());
}

TEST(SceneTest, CollectCommandsOpacityMultipliesAlongHierarchy)
{
    Scene scene;
    auto  parent = vn::make_shared<Group>();
    auto  child  = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri");
    parent->addChild(child);
    parent->setOpacity(0.5f);
    child->setOpacity(0.5f);
    scene.setRoot(parent);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_NEAR(commands[0].opacity, 0.25f, 1e-5f);
    EXPECT_TRUE(commands[0].isTransparent());
}

// ============ Camera ============

TEST(CameraTest, Defaults)
{
    Camera cam;
    EXPECT_EQ(cam.projectionType(), Camera::ProjectionType::Perspective);
    ASSERT_TRUE(cam.fieldOfView().has_value());
    EXPECT_NEAR(*cam.fieldOfView(), 45.0, 1e-9);
    EXPECT_FALSE(cam.orthographicWindow().has_value()) << "an orthographic window is absent on a perspective camera";
    EXPECT_NEAR(cam.nearPlane(), 0.1, 1e-9);
    EXPECT_NEAR(cam.farPlane(), 1000.0, 1e-9);
    EXPECT_EQ(cam.eye(), Vec3d(0, 0, 5));
    EXPECT_EQ(cam.target(), Vec3d(0, 0, 0));
    EXPECT_EQ(cam.up(), Vec3d(0, 1, 0));
}

TEST(CameraTest, ViewMatrixLooksAtTarget)
{
    Camera cam;
    cam.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));

    Mat4d view                = cam.viewMatrix();
    // Camera looking down -Z: the origin should be at z = -5 in view space.
    const auto origin_in_view = view * vn::math::Point3d(0, 0, 0);
    EXPECT_NEAR(origin_in_view.x, 0.0, 1e-6);
    EXPECT_NEAR(origin_in_view.y, 0.0, 1e-6);
    EXPECT_NEAR(origin_in_view.z, -5.0, 1e-6);
}

TEST(CameraTest, ScreenToWorldRayCenter)
{
    Camera cam;
    cam.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam.setPerspective(60.0, 0.1, 1000.0);
    // The picture's shape is the CAMERA's own state (one camera, one picture shape): 4:3 here.
    cam.setAspect(800.0 / 600.0);

    // Screen center maps to a ray through the target.
    vn::geom::spatial::Rayd ray = cam.screenToWorldRay(Vec2d(0.5, 0.5));
    EXPECT_NEAR(ray.origin.x, 0.0, 1e-6);
    EXPECT_NEAR(ray.origin.y, 0.0, 1e-6);
    EXPECT_NEAR(ray.origin.z, 5.0, 1e-6);
    // Direction should point towards -Z.
    EXPECT_NEAR(ray.direction.z, -1.0, 1e-6);
    EXPECT_NEAR(ray.direction.x, 0.0, 1e-6);
}

TEST(CameraTest, TheOrthographicWindowIsKeptWhole)
{
    // Only the height used to survive setOrthographic(), so a backend that rebuilds the
    // projection from the camera's parameters rendered a CENTRED window while the engine culled with the
    // off-centre one it was given: content outside the rendered view was kept, and content inside it ...
    // was culled. The window is the whole frustum in view space, so all four bounds are part of it.
    Camera cam;
    cam.setOrthographic(-2.0, 6.0, -1.0, 3.0, 0.5, 100.0);

    EXPECT_EQ(cam.projectionType(), Camera::ProjectionType::Orthographic);
    EXPECT_FALSE(cam.fieldOfView().has_value()) << "a field of view is absent on an orthographic camera";
    const std::optional<Camera::OrthographicWindow> window = cam.orthographicWindow();
    ASSERT_TRUE(window.has_value());
    EXPECT_NEAR(window->left, -2.0, 1e-9);
    EXPECT_NEAR(window->right, 6.0, 1e-9);
    EXPECT_NEAR(window->bottom, -1.0, 1e-9);
    EXPECT_NEAR(window->top, 3.0, 1e-9);
    EXPECT_NEAR(window->width(), 8.0, 1e-9);
    EXPECT_NEAR(window->height(), 4.0, 1e-9);

    // The stored window IS the projection: the matrix's own centre (what maps to NDC 0,0) is the
    // window's centre — ((left + right) / 2, (bottom + top) / 2) — and not the view axis.
    const auto window_centre = cam.projectionMatrix() * vn::math::Point3d(2.0, 1.0, -0.5);
    EXPECT_NEAR(window_centre.x, 0.0, 1e-9) << "x = 2 is the centre of a [-2, 6] window";
    EXPECT_NEAR(window_centre.y, 0.0, 1e-9) << "y = 1 is the centre of a [-1, 3] window";
    // ...and the bounds map to the NDC edges, so the window really is the projected frustum.
    const auto left_edge = cam.projectionMatrix() * vn::math::Point3d(-2.0, -1.0, -0.5);
    EXPECT_NEAR(left_edge.x, -1.0, 1e-9);
    EXPECT_NEAR(left_edge.y, -1.0, 1e-9);
    const auto right_edge = cam.projectionMatrix() * vn::math::Point3d(6.0, 3.0, -0.5);
    EXPECT_NEAR(right_edge.x, 1.0, 1e-9);
    EXPECT_NEAR(right_edge.y, 1.0, 1e-9);
}

TEST(CameraTest, TheOrthographicPickingRayTravelsAcrossTheWindow)
{
    // The same window drives picking: screen [0, 1] maps onto [left, right] x [bottom, top], so the
    // corner of the screen asks about the corner of the window (a centred ray would answer about a
    // frustum the camera does not use). The origin travels on the NEAR plane - where the pixel crosses
    // the projection's own near end (see CameraSnapshot::screenRay); the eye plane would be a different
    // depth for the same line.
    Camera cam;
    cam.lookAt(Vec3d(0, 0, 10), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam.setOrthographic(-2.0, 6.0, -1.0, 3.0, 0.5, 100.0);

    const vn::geom::spatial::Rayd centre = cam.screenToWorldRay(Vec2d(0.5, 0.5));
    EXPECT_NEAR(centre.origin.x, 2.0, 1e-6) << "the window's horizontal centre is x = (+2 + 6)/2";
    EXPECT_NEAR(centre.origin.y, 1.0, 1e-6) << "its vertical centre is y = (-1 + 3)/2";
    EXPECT_NEAR(centre.origin.z, 10.0 - 0.5, 1e-6) << "the near plane is 0.5 in front of the eye";
    EXPECT_NEAR(centre.direction.z, -1.0, 1e-6);

    // Bottom-left of the screen: the window's bottom-left corner, and every ray parallel to the view
    // direction (that is what makes an orthographic projection orthographic).
    const vn::geom::spatial::Rayd bottom_left = cam.screenToWorldRay(Vec2d(0.0, 1.0));
    EXPECT_NEAR(bottom_left.origin.x, -2.0, 1e-6);
    EXPECT_NEAR(bottom_left.origin.y, -1.0, 1e-6);
    EXPECT_NEAR(bottom_left.origin.z, 10.0 - 0.5, 1e-6);
    EXPECT_NEAR(bottom_left.direction.z, -1.0, 1e-6);

    const vn::geom::spatial::Rayd top_right = cam.screenToWorldRay(Vec2d(1.0, 0.0));
    EXPECT_NEAR(top_right.origin.x, 6.0, 1e-6);
    EXPECT_NEAR(top_right.origin.y, 3.0, 1e-6);
    EXPECT_NEAR(top_right.origin.z, 10.0 - 0.5, 1e-6);
}

TEST(CameraTest, ThePickingRayIsBuiltFromTheViewMatrixBasis)
{
    // The ray used to rebuild its basis from eye/target/up with a bare cross product, which divides by a
    // length near zero when the up vector is parallel to the view direction: lookAt() resolves that case
    // by picking a reference axis, so the picture was fine while picking returned NaNs. Building the ray
    // from the view matrix's own rows makes the two the same computation, degenerate case included.
    Camera cam;
    // Up parallel to the view direction (looking down -Y with up = +Y).
    cam.lookAt(Vec3d(0, 10, 0), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam.setPerspective(60.0, 0.1, 1000.0);

    const vn::geom::spatial::Rayd ray = cam.screenToWorldRay(Vec2d(0.5, 0.5));
    EXPECT_TRUE(std::isfinite(ray.direction.x));
    EXPECT_TRUE(std::isfinite(ray.direction.y));
    EXPECT_TRUE(std::isfinite(ray.direction.z));
    EXPECT_NEAR(ray.direction.length(), 1.0, 1e-9);
    // The centre ray is the view direction, exactly as the view matrix defines it.
    EXPECT_NEAR(ray.direction.y, -1.0, 1e-6);
    EXPECT_NEAR(ray.origin.y, 10.0, 1e-6);

    // A screen point off the centre turns towards the VIEW MATRIX's right/up rows: the ray has to be
    // built from the basis the picture uses, which is the only basis the degenerate case leaves intact.
    const Mat4d                   view = cam.viewMatrix();
    const Vec3d                   right(view.element(0, 0), view.element(0, 1), view.element(0, 2));
    const Vec3d                   up(view.element(1, 0), view.element(1, 1), view.element(1, 2));
    const vn::geom::spatial::Rayd off_centre = cam.screenToWorldRay(Vec2d(0.9, 0.1));
    EXPECT_TRUE(std::isfinite(off_centre.direction.x));
    EXPECT_TRUE(std::isfinite(off_centre.direction.y));
    EXPECT_TRUE(std::isfinite(off_centre.direction.z));
    EXPECT_NEAR(off_centre.direction.length(), 1.0, 1e-9);
    EXPECT_GT(off_centre.direction.dot(right), 0.0) << "a point right of centre must aim towards +right";
    EXPECT_GT(off_centre.direction.dot(up), 0.0) << "and a point above centre towards +up";
    // Perspective keeps the eye as the origin for every ray; only the direction turns.
    EXPECT_NEAR(off_centre.origin.y, 10.0, 1e-6);
}

TEST(CameraTest, TheProjectionIsBuiltForTheCamerasOwnShape)
{
    // ONE CAMERA, ONE PICTURE SHAPE (see the class note): the shape is state the camera holds, so the same
    // camera answers ONE projection - and a host that wants the same eye at another shape states it (or uses
    // another camera). Only the HORIZONTAL scale follows the shape: the vertical fov is the camera's own
    // parameter.
    Camera cam;
    cam.setPerspective(60.0, 0.1, 100.0);

    EXPECT_DOUBLE_EQ(cam.aspect(), 1.0) << "a camera is born square, which is what a headless picture is";
    const Mat4d square = cam.projectionMatrix();

    cam.setAspect(2.0);
    EXPECT_DOUBLE_EQ(cam.aspect(), 2.0);
    const Mat4d wide = cam.projectionMatrix();
    EXPECT_NEAR(wide.element(0, 0), square.element(0, 0) / 2.0, 1e-9) << "twice as wide a picture halves the world's x scale";
    EXPECT_NEAR(wide.element(1, 1), square.element(1, 1), 1e-9) << "the vertical fov belongs to the camera";

    // An ORTHOGRAPHIC camera is not fitted to a shape at all: its window already IS one (the shadow-map and the
    // tiled-window case), so the aspect is not folded in.
    Camera ortho;
    ortho.setOrthographic(-2.0, 2.0, -1.0, 1.0, 0.1, 100.0);
    const Mat4d square_window = ortho.projectionMatrix();
    ortho.setAspect(16.0 / 9.0);
    EXPECT_TRUE(square_window.isEqual(ortho.projectionMatrix(), 1e-12)) << "an orthographic window carries its own shape, whatever the camera's aspect says";
}

TEST(CameraTest, AnAspectThatCannotExistIsRefusedInsteadOfStretchingThePicture)
{
    // A shape the projection cannot be built with is refused, not stored: zero divides the horizontal scale by
    // zero, a negative shape flips the picture, NaN poisons every projection built from it, and +infinity
    // collapses the horizontal scale to zero. A refused call changes NOTHING.
    Camera cam;
    cam.setPerspective(60.0, 0.1, 100.0);
    cam.setAspect(2.0);
    const Mat4d before = cam.projectionMatrix();

    EXPECT_THROW(cam.setAspect(0.0), std::invalid_argument) << "zero divides the horizontal scale";
    EXPECT_THROW(cam.setAspect(-3.0), std::invalid_argument) << "a negative shape flips the picture";
    EXPECT_THROW(cam.setAspect(std::nan("")), std::invalid_argument) << "a non-finite shape lies in no range";
    EXPECT_THROW(cam.setAspect(std::numeric_limits<double>::infinity()), std::invalid_argument)
        << "an infinite shape collapses the horizontal scale";

    EXPECT_DOUBLE_EQ(cam.aspect(), 2.0) << "the last GOOD shape stays in force";
    EXPECT_TRUE(before.isEqual(cam.projectionMatrix(), 1e-12)) << "a refused plan changed nothing";
}

TEST(CameraTest, AProjectionThatCannotExistIsRefusedInsteadOfDrawn)
{
    // The matrix takes `1 / tan(fovy / 2)` - zero or infinite at 0 and 180 degrees - and divides by
    // `(z_near - z_far)`, which is zero when the planes meet, so each of those states produced a matrix of NaNs and a
    // frame drew nothing at all, with no report. Invalid input throws (the Texture precedent) and stores NOTHING.
    Camera cam;
    cam.setPerspective(60.0, 0.1, 100.0);
    const Mat4d before = cam.projectionMatrix();

    EXPECT_THROW(cam.setPerspective(0.0, 0.1, 100.0), std::invalid_argument) << "tan(0) is zero";
    EXPECT_THROW(cam.setPerspective(180.0, 0.1, 100.0), std::invalid_argument) << "tan(90 degrees) is infinite";
    EXPECT_THROW(cam.setPerspective(std::nan(""), 0.1, 100.0), std::invalid_argument) << "a non-finite field of view lies in no range";
    EXPECT_THROW(cam.setPerspective(60.0, 0.0, 100.0), std::invalid_argument) << "the near plane is stated > 0";
    EXPECT_THROW(cam.setPerspective(60.0, -1.0, 100.0), std::invalid_argument);
    EXPECT_THROW(cam.setPerspective(60.0, 1.0, 1.0), std::invalid_argument) << "planes that meet divide by zero";
    EXPECT_THROW(cam.setPerspective(60.0, 2.0, 1.0), std::invalid_argument) << "the far plane is behind the near one";
    EXPECT_THROW(cam.setPerspective(60.0, 0.1, std::numeric_limits<double>::infinity()), std::invalid_argument)
        << "an infinite far plane leaves the z row as infinity / infinity";

    ASSERT_TRUE(cam.fieldOfView().has_value());
    EXPECT_NEAR(*cam.fieldOfView(), 60.0, 1e-12);
    EXPECT_DOUBLE_EQ(cam.nearPlane(), 0.1);
    EXPECT_DOUBLE_EQ(cam.farPlane(), 100.0);
    EXPECT_TRUE(before.isEqual(cam.projectionMatrix(), 1e-12)) << "a refused projection changed nothing";

    // THE RANGE'S EDGES ARE LEGAL: only the singular values are refused.
    EXPECT_NO_THROW(cam.setPerspective(0.5, 1e-4, 1e6));
    EXPECT_NO_THROW(cam.setPerspective(179.5, 0.1, 0.2));
}

TEST(CameraTest, AViewThatCannotExistIsRefusedInsteadOfDrawingNothing)
{
    // the view half. `vn::math::lookAt` normalises `eye - target`, and a zero vector normalises to zero,
    // so a camera whose eye IS its target got a ZERO view matrix - every draw collapsed into nothing, with no report.
    // A zero up cannot be stated back either. A PARALLEL up is the documented legal case (the view basis picks the
    // axis least parallel to the direction, which is what a camera looking straight up needs), so it stays accepted.
    Camera      cam;
    const Mat4d before = cam.viewMatrix();

    EXPECT_THROW(cam.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 5), Vec3d(0, 1, 0)), std::invalid_argument) << "a zero direction has no view";
    EXPECT_THROW(cam.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 0, 0)), std::invalid_argument) << "a zero up cannot be stored normalised";
    EXPECT_THROW(cam.lookAt(Vec3d(std::nan(""), 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0)), std::invalid_argument);
    EXPECT_THROW(cam.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, std::numeric_limits<double>::infinity(), 0)), std::invalid_argument);

    EXPECT_TRUE(before.isEqual(cam.viewMatrix(), 1e-12)) << "a refused view changed nothing";
    EXPECT_EQ(cam.eye(), Vec3d(0, 0, 5)) << "the view in force stays in force";

    EXPECT_NO_THROW(cam.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 0, 1))) << "an up parallel to the view is resolved by the basis, not refused";
    EXPECT_EQ(cam.up(), Vec3d(0, 0, 1)) << "the accessors answer what was stated (see lookAt)";

    // A DIRECTION'S LENGTH IS NOT PART OF IT: the maths is handed the NORMALISED up, so a host that states
    // (0, 1e-12, 0) gets the same view as (0, 1, 0). The raw vector would have failed the maths' parallelism test
    // (`isZero((up x f).length2(), 1e-8)` - a scaled quantity) and rolled the picture instead. This is also why the
    // refusal above is `length2() > 0` and not a magnitude threshold: only a vector that cannot be normalised has no
    // direction.
    Camera plain;
    plain.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1e-12, 0));
    EXPECT_TRUE(plain.viewMatrix().isEqual(cam.viewMatrix(), 1e-12)) << "a short up states the same direction";
    EXPECT_EQ(cam.up(), Vec3d(0, 1, 0)) << "and it is stored as the direction, not as the length";
}

TEST(CameraTest, AnOrthographicWindowThatCannotExistIsRefusedInsteadOfDrawingNothing)
{
    // The sibling rule: `vn::math::ortho` divides by (right - left), (top - bottom) and (z_far - z_near), so a window
    // with no width or height, or two planes that meet, builds an infinite matrix that draws nothing. A MIRRORED window
    // (left > right) and a zero near plane are LEGAL - a parallel picture has no eye and the shadow preset starts at
    // 0 - so the test is "not degenerate", not a range.
    Camera cam;
    cam.setOrthographic(-2.0, 2.0, -1.0, 1.0, 0.5, 100.0);
    const Mat4d before = cam.projectionMatrix();

    EXPECT_THROW(cam.setOrthographic(1.0, 1.0, -1.0, 1.0, 0.5, 100.0), std::invalid_argument) << "no width";
    EXPECT_THROW(cam.setOrthographic(-2.0, 2.0, 1.0, 1.0, 0.5, 100.0), std::invalid_argument) << "no height";
    EXPECT_THROW(cam.setOrthographic(-2.0, 2.0, -1.0, 1.0, 5.0, 5.0), std::invalid_argument) << "the planes meet";
    EXPECT_THROW(cam.setOrthographic(-2.0, std::numeric_limits<double>::infinity(), -1.0, 1.0, 0.5, 100.0), std::invalid_argument);

    EXPECT_TRUE(before.isEqual(cam.projectionMatrix(), 1e-12)) << "a refused window changed nothing";
    EXPECT_EQ(cam.projectionType(), Camera::ProjectionType::Orthographic);

    EXPECT_NO_THROW(cam.setOrthographic(2.0, -2.0, 1.0, -1.0, 0.0, 100.0)) << "a mirrored window flips an axis";
    EXPECT_DOUBLE_EQ(cam.nearPlane(), 0.0) << "a parallel picture may start at 0";
}

// ============ CameraManipulator ============

TEST(CameraManipulatorTest, OrbitKeepsTarget)
{
    auto cam = vn::make_shared<Camera>();
    // Z-up framing: eye in the x = 0 plane, elevated above the horizon, so a
    // yaw sweep rotates the eye off the original azimuth.
    cam->lookAt(Vec3d(0, 10, 6), Vec3d(0, 0, 0), Vec3d(0, 0, 1));

    OrbitCameraManipulator manip(cam.get());
    manip.orbit(0.5, 0.0);

    // Target remains fixed at origin.
    EXPECT_NEAR(cam->target().x, 0.0, 1e-6);
    EXPECT_NEAR(cam->target().y, 0.0, 1e-6);
    EXPECT_NEAR(cam->target().z, 0.0, 1e-6);
    // Eye moved off the original axis (x was 0 before the orbit).
    EXPECT_GT(std::abs(cam->eye().x), 1e-3);
}

TEST(CameraManipulatorTest, DollyChangesDistance)
{
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 10), Vec3d(0, 0, 0), Vec3d(0, 1, 0));

    OrbitCameraManipulator manip(cam.get());
    const double           before = manip.orbitDistance();
    manip.dolly(0.5);
    EXPECT_LT(manip.orbitDistance(), before);
    const double distance = (cam->eye() - cam->target()).length();
    EXPECT_NEAR(distance, manip.orbitDistance(), 1e-6);
}

TEST(CameraManipulatorTest, PressOnGeometryKeepsCentre)
{
    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(0, 0, 0), nullptr, u8"tri"));

    auto cam = vn::make_shared<Camera>();
    // Aim at a point BEHIND the triangle plane, so the centre-pixel ray hits
    // the triangle surface at a point different from the current target.
    const Vec3d eye(0, 0, 5);
    const Vec3d target(0.3, 0.3, -6.0);
    cam->lookAt(eye, target, Vec3d(0, 1, 0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    const std::optional<Vec3d> hit = manip.pickAt(400.0, 300.0);
    ASSERT_TRUE(hit.has_value());
    EXPECT_NEAR(hit->z, 0.0, 1e-6); // on the triangle plane (in front of target)

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = 400.0;
    press.y       = 300.0;
    press.pressed = true;
    manip.onMousePress(press);

    // A rotate press on the model must not re-aim or jump: the orbit centre
    // and the eye both stay put until the user actually drags (the pressed
    // point is then used as the rotation pivot).
    EXPECT_NEAR(manip.orbitCenter().x, target.x, 1e-6);
    EXPECT_NEAR(manip.orbitCenter().y, target.y, 1e-6);
    EXPECT_NEAR(manip.orbitCenter().z, target.z, 1e-6);
    EXPECT_NEAR(cam->eye().x, eye.x, 1e-6);
    EXPECT_NEAR(cam->eye().y, eye.y, 1e-6);
    EXPECT_NEAR(cam->eye().z, eye.z, 1e-6);
}

TEST(CameraManipulatorTest, PressOnEmptyKeepsCentre)
{
    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(2, 0, -3), nullptr, u8"tri"));

    auto cam = vn::make_shared<Camera>();
    // Look at the origin; the triangle sits off to the right, so the centre
    // pixel ray misses it.
    const Vec3d eye(0, 0, 5);
    cam->lookAt(eye, Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    EXPECT_FALSE(manip.pickAt(400.0, 300.0).has_value());

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = 400.0;
    press.y       = 300.0;
    press.pressed = true;
    manip.onMousePress(press);

    // Pressing empty space must not move the centre either.
    EXPECT_NEAR(manip.orbitCenter().x, 0.0, 1e-6);
    EXPECT_NEAR(manip.orbitCenter().y, 0.0, 1e-6);
    EXPECT_NEAR(manip.orbitCenter().z, 0.0, 1e-6);
    EXPECT_NEAR(cam->eye().x, eye.x, 1e-6);
    EXPECT_NEAR(cam->eye().y, eye.y, 1e-6);
    EXPECT_NEAR(cam->eye().z, eye.z, 1e-6);
}

TEST(CameraManipulatorTest, OrbitDragPivotsAboutThePickedPointUnderTheCursor)
{
    Scene scene;
    scene.setRoot(makeTriangleNodeInXZ(Vec3d(2.0, 0.0, 1.0), nullptr, u8"tri"));

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    const auto [press_x, press_y] = projectToPixels(*cam, Vec3d(7.0 / 3.0, 0.0, 2.0 / 3.0), 800.0, 600.0);
    const std::optional<Vec3d> hit = manip.pickAt(press_x, press_y);
    ASSERT_TRUE(hit.has_value()) << "the fixture triangle must cover the press pixel";
    const Vec3d anchor = *hit;
    const auto  before = projectToPixels(*cam, anchor, 800.0, 600.0);

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = press_x;
    press.y       = press_y;
    press.pressed = true;
    manip.onMousePress(press);

    const Vec3d  eye0  = cam->eye();
    const double dist0 = manip.orbitDistance();

    vn::windowing::MouseEvent move;
    move.pressed = true;
    move.x       = press_x + 80.0;
    move.y       = press_y + 30.0;
    manip.onMouseMove(move);

    const auto after = projectToPixels(*cam, anchor, 800.0, 600.0);
    EXPECT_NEAR(after.first, before.first, 1e-6) << "the grabbed point stays pinned under the cursor";
    EXPECT_NEAR(after.second, before.second, 1e-6) << "the grabbed point stays pinned under the cursor";
    EXPECT_GT((cam->eye() - eye0).length(), 0.1) << "the drag turns the view about the anchor";
    EXPECT_NEAR(manip.orbitDistance(), dist0, 1e-9) << "a rigid pivot rotation keeps the eye-to-target distance";
    EXPECT_GT(cam->up().z, 0.0) << "the turntable keeps the horizon level";
}

TEST(CameraManipulatorTest, OrbitDragPivotsAboutTheSceneCentreOnEmptySpace)
{
    Scene scene;
    scene.setRoot(makeTriangleNodeInXZ(Vec3d(2.0, 0.0, 1.0), nullptr, u8"tri"));
    const vn::math::Point3d box_centre = scene.boundingBox().center();
    const Vec3d             anchor(box_centre.x, box_centre.y, box_centre.z);

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    const double press_x = 40.0;
    const double press_y = 40.0;
    ASSERT_FALSE(manip.pickAt(press_x, press_y).has_value()) << "the press pixel must miss the triangle";
    const auto before = projectToPixels(*cam, anchor, 800.0, 600.0);

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = press_x;
    press.y       = press_y;
    press.pressed = true;
    manip.onMousePress(press);

    vn::windowing::MouseEvent move;
    move.pressed = true;
    move.x       = press_x + 70.0;
    move.y       = press_y + 25.0;
    manip.onMouseMove(move);

    const auto after = projectToPixels(*cam, anchor, 800.0, 600.0);
    EXPECT_NEAR(after.first, before.first, 1e-6) << "empty-space rotation pivots about the scene centre";
    EXPECT_NEAR(after.second, before.second, 1e-6) << "empty-space rotation pivots about the scene centre";
    EXPECT_GT(cam->up().z, 0.0);
}

TEST(CameraManipulatorTest, OrbitDragLevelsARolledCameraWithoutMovingThePivot)
{
    Scene scene;
    scene.setRoot(makeTriangleNodeInXZ(Vec3d(2.0, 0.0, 1.0), nullptr, u8"tri"));

    auto cam = vn::make_shared<Camera>();
    // Level +Z up turned 30 degrees about the view axis (forward = -Y).
    const Vec3d rolled_up(-0.5, 0.0, std::sqrt(3.0) * 0.5);
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), rolled_up);
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    const auto [press_x, press_y] = projectToPixels(*cam, Vec3d(7.0 / 3.0, 0.0, 2.0 / 3.0), 800.0, 600.0);
    const std::optional<Vec3d> hit = manip.pickAt(press_x, press_y);
    ASSERT_TRUE(hit.has_value());
    const Vec3d anchor = *hit;
    const auto  before = projectToPixels(*cam, anchor, 800.0, 600.0);

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = press_x;
    press.y       = press_y;
    press.pressed = true;
    manip.onMousePress(press);

    vn::windowing::MouseEvent move;
    move.pressed = true;
    move.x       = press_x + 60.0;
    move.y       = press_y + 20.0;
    manip.onMouseMove(move);

    const auto after = projectToPixels(*cam, anchor, 800.0, 600.0);
    EXPECT_NEAR(after.first, before.first, 1e-6) << "levelling about the view axis through the anchor keeps it pinned";
    EXPECT_NEAR(after.second, before.second, 1e-6) << "levelling about the view axis through the anchor keeps it pinned";

    const Vec3d world_up{ 0.0, 0.0, 1.0 };
    const Vec3d fwd   = (cam->target() - cam->eye()).normalized();
    const Vec3d level = (world_up - fwd * fwd.dot(world_up)).normalized();
    EXPECT_NEAR(cam->up().normalized().dot(level), 1.0, 1e-9) << "the turntable restores the level horizon";
}

TEST(CameraManipulatorTest, TrackballDragPivotsAboutThePickedPointUnderTheCursor)
{
    Scene scene;
    scene.setRoot(makeTriangleNodeInXZ(Vec3d(2.0, 0.0, 1.0), nullptr, u8"tri"));

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.setMode(CameraManipulator::Mode::Trackball);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    const auto [press_x, press_y] = projectToPixels(*cam, Vec3d(7.0 / 3.0, 0.0, 2.0 / 3.0), 800.0, 600.0);
    const std::optional<Vec3d> hit = manip.pickAt(press_x, press_y);
    ASSERT_TRUE(hit.has_value());
    const Vec3d anchor = *hit;
    const auto  before = projectToPixels(*cam, anchor, 800.0, 600.0);

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = press_x;
    press.y       = press_y;
    press.pressed = true;
    manip.onMousePress(press);

    const Vec3d  up0   = cam->up();
    const double dist0 = manip.orbitDistance();

    vn::windowing::MouseEvent move;
    move.pressed = true;
    move.x       = press_x + 80.0;
    move.y       = press_y + 30.0;
    manip.onMouseMove(move);

    const auto after = projectToPixels(*cam, anchor, 800.0, 600.0);
    EXPECT_NEAR(after.first, before.first, 1e-6) << "the trackball keeps the grabbed point pinned under the cursor";
    EXPECT_NEAR(after.second, before.second, 1e-6) << "the trackball keeps the grabbed point pinned under the cursor";
    EXPECT_GT((cam->up() - up0).length(), 0.01) << "the trackball carries the up with the rotation";
    EXPECT_NEAR(manip.orbitDistance(), dist0, 1e-9) << "a rigid pivot rotation keeps the eye-to-target distance";
}

TEST(CameraManipulatorTest, PivotRotationsRefuseWhenTheEyeSitsOnThePivot)
{
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get());
    const Vec3d  eye    = cam->eye();
    const Vec3d  target = cam->target();
    const Vec3d  up     = cam->up();

    manip.orbitAbout(eye, 0.5, 0.2);
    EXPECT_EQ(cam->eye(), eye) << "an orbit whose pivot is the eye has no radius to turn";
    EXPECT_EQ(cam->target(), target);
    EXPECT_EQ(cam->up(), up);

    manip.tumbleAbout(eye, 0.5, 0.2);
    EXPECT_EQ(cam->eye(), eye) << "a tumble whose pivot is the eye has no radius to turn";
    EXPECT_EQ(cam->target(), target);
    EXPECT_EQ(cam->up(), up);
}

TEST(CameraManipulatorTest, RotateDragOrbitsAboutTheCentre)
{
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get());
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = 400.0;
    press.y       = 300.0;
    press.pressed = true;
    manip.onMousePress(press);

    const Vec3d  centre = manip.orbitCenter();
    const double dist0  = manip.orbitDistance();
    const Vec3d  eye0   = cam->eye();

    vn::windowing::MouseEvent move;
    move.pressed = true;
    move.x       = 480.0;
    move.y       = 330.0;
    manip.onMouseMove(move);

    // The default Orbit drag is a turntable: the eye travels on the sphere
    // around the orbit centre, so the centre and the eye-to-centre radius are
    // unchanged, the eye has actually moved, and the horizon stays level.
    EXPECT_NEAR(manip.orbitCenter().x, centre.x, 1e-9);
    EXPECT_NEAR(manip.orbitCenter().y, centre.y, 1e-9);
    EXPECT_NEAR(manip.orbitCenter().z, centre.z, 1e-9);
    EXPECT_NEAR(manip.orbitDistance(), dist0, 1e-9);
    EXPECT_GT((cam->eye() - eye0).length(), 0.1) << "the drag must turn the view";
    EXPECT_GT(cam->up().z, 0.0) << "a turntable keeps the horizon level";
}

TEST(CameraManipulatorTest, OrbitDragStopsAtThePoleAndKeepsTheHorizonLevel)
{
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get());
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = 400.0;
    press.y       = 300.0;
    press.pressed = true;
    manip.onMousePress(press);

    vn::windowing::MouseEvent move;
    move.pressed = true;
    move.x       = 400.0;

    // A long downward drag tries to go over the top. A turntable stops at the
    // pole: the eye approaches the top, the up stays on the level side (never
    // upside down), and the view direction never crosses the pole.
    for (int i = 0; i < 300; ++i) {
        move.y = 300.0 + (i + 1);
        manip.onMouseMove(move);
        EXPECT_GE(cam->up().z, -1e-12) << "the horizon never turns upside down";
        const Vec3d f = (cam->target() - cam->eye()).normalized();
        EXPECT_GE(f.z, -1.0 - 1e-12) << "the view never crosses the pole";
    }

    const Vec3d fwd = (cam->target() - cam->eye()).normalized();
    EXPECT_NEAR(fwd.z, -1.0, 1e-9) << "the drag reached the top view and stopped there";
    EXPECT_NEAR(cam->up().z, 0.0, 1e-9) << "the top view's up is horizontal, not upside down";

    // A horizontal drag at the pole is a spin: the eye stays on the pole and
    // the picture turns, while the elevation clamp keeps the direction fixed.
    const Vec3d eye0 = cam->eye();
    move.x           = 410.0;
    manip.onMouseMove(move);
    EXPECT_NEAR((cam->eye() - eye0).length(), 0.0, 1e-9) << "the eye is on the pole, so a yaw does not move it";
    EXPECT_NEAR(cam->up().z, 0.0, 1e-9) << "the spin keeps the up horizontal";
}

TEST(CameraManipulatorTest, AHorizontalDragFollowsTheCursorAtEveryElevation)
{
    // The turntable's horizontal response is proportional to cos(pitch): full at
    // the horizon, smaller as the view rises, and zero exactly at the pole - but
    // never negative, so a right drag always sends the camera to the picture's
    // left and the model follows the cursor.
    for (const double pitch_deg : { 0.0, 45.0, 80.0 }) {
        auto cam = vn::make_shared<Camera>();
        cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
        cam->setPerspective(60.0, 0.1, 1000.0);

        OrbitCameraManipulator manip(cam.get());
        manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });
        manip.orbit(0.0, pitch_deg * vn::math::DEG_TO_RAD);

        vn::windowing::MouseEvent press;
        press.button  = vn::windowing::MouseButton::Left;
        press.x       = 400.0;
        press.y       = 300.0;
        press.pressed = true;
        manip.onMousePress(press);

        const Vec3d fwd0   = (cam->target() - cam->eye()).normalized();
        const Vec3d right0 = fwd0.cross(cam->up()).normalized();
        const Vec3d eye0   = cam->eye();

        vn::windowing::MouseEvent move;
        move.pressed = true;
        move.x       = 410.0;
        move.y       = 300.0;
        manip.onMouseMove(move);

        const double eye_screen_dx = (cam->eye() - eye0).dot(right0);
        EXPECT_LT(eye_screen_dx, 0.0) << "a right drag must move the camera to the picture's left at " << pitch_deg << " deg";
        EXPECT_GT(std::abs(eye_screen_dx), 0.01) << "the drag must actually turn the view at " << pitch_deg << " deg";
        EXPECT_GT(cam->up().z, 0.0) << "the horizon stays level at " << pitch_deg << " deg";
    }
}

TEST(CameraManipulatorTest, ATrackballDragTumblesAboutTheCentreAndFollowsTheCursor)
{
    // A Trackball is the same orbit sphere as the turntable, turned about the PICTURE's own axes: the centre and the
    // eye-to-centre distance are unchanged, but a horizontal drag still moves the camera to the picture's left (the
    // model follows the cursor). The up is carried with the rotation instead of being levelled.
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get());
    manip.setMode(CameraManipulator::Mode::Trackball);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = 400.0;
    press.y       = 300.0;
    press.pressed = true;
    manip.onMousePress(press);

    const Vec3d  centre = manip.orbitCenter();
    const double dist0  = manip.orbitDistance();
    const Vec3d  eye0   = cam->eye();
    const Vec3d  fwd0   = (cam->target() - cam->eye()).normalized();
    const Vec3d  right0 = fwd0.cross(cam->up()).normalized();
    const Vec3d  up0    = cam->up();

    vn::windowing::MouseEvent move;
    move.pressed = true;
    move.x       = 440.0;
    move.y       = 330.0;
    manip.onMouseMove(move);

    EXPECT_NEAR(manip.orbitCenter().x, centre.x, 1e-9);
    EXPECT_NEAR(manip.orbitCenter().y, centre.y, 1e-9);
    EXPECT_NEAR(manip.orbitCenter().z, centre.z, 1e-9);
    EXPECT_NEAR(manip.orbitDistance(), dist0, 1e-9) << "a trackball turns about the centre, it does not travel";
    EXPECT_GT((cam->eye() - eye0).length(), 0.1) << "the drag must turn the view";
    EXPECT_LT((cam->eye() - eye0).dot(right0), 0.0) << "a right drag moves the camera to the picture's left";
    EXPECT_GT((cam->eye() - eye0).dot(up0), 0.0) << "a downward drag lifts the camera, so the picture follows it down";
    EXPECT_GT((cam->up() - up0).length(), 0.01) << "the up is carried with the rotation, not levelled";
}

TEST(CameraManipulatorTest, ATrackballCrossesThePoleWithoutFlippingItsUp)
{
    // The free tumble's defining freedom: a long downward drag carries the up over the pole instead of stopping at
    // it. The up stays continuous through the crossing (no sudden 180 deg flip), and the orbit state is unchanged.
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get());
    manip.setMode(CameraManipulator::Mode::Trackball);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = 400.0;
    press.y       = 300.0;
    press.pressed = true;
    manip.onMousePress(press);

    const Vec3d  centre = manip.orbitCenter();
    const double dist0  = manip.orbitDistance();
    const Vec3d  fwd0   = (cam->target() - cam->eye()).normalized();

    vn::windowing::MouseEvent move;
    move.pressed = true;
    move.x       = 400.0;
    Vec3d prev_up = cam->up();
    for (int i = 0; i < 300; ++i) {
        move.y = 300.0 + (i + 1);
        manip.onMouseMove(move);
        EXPECT_GT(cam->up().dot(prev_up), 0.0) << "the up never flips 180 degrees in one step";
        prev_up = cam->up();
    }

    EXPECT_LT(cam->up().z, -0.9) << "a trackball may pass over the pole and end upside down";
    const Vec3d fwd = (cam->target() - cam->eye()).normalized();
    EXPECT_LT(fwd.dot(fwd0), 0.0) << "the view crossed the pole";
    EXPECT_NEAR(manip.orbitCenter().x, centre.x, 1e-9);
    EXPECT_NEAR(manip.orbitCenter().y, centre.y, 1e-9);
    EXPECT_NEAR(manip.orbitCenter().z, centre.z, 1e-9);
    EXPECT_NEAR(manip.orbitDistance(), dist0, 1e-9);

    // The yaw axis is the PICTURE's up, not the world up: a right drag keeps moving the camera to the picture's left
    // even now that the picture is upside down. A world-up yaw would reverse here, which is why the gesture is a mode
    // of its own rather than a flag on the turntable.
    const Vec3d eye_before   = cam->eye();
    const Vec3d right_before = fwd.cross(cam->up()).normalized();
    move.x                   = 410.0; // a right drag from the long downward drag's last x
    manip.onMouseMove(move);
    EXPECT_LT((cam->eye() - eye_before).dot(right_before), 0.0)
        << "the horizontal direction stays screen-consistent after the roll";
}

TEST(CameraManipulatorTest, ThePreferenceSeedsEveryManipulatorAndIsFollowedWhileItLives)
{
    // "Turntable or trackball" is the USER's habit, not one picture's property (Blender and Fusion 360 keep it in
    // Preferences for exactly this reason): a manipulator starts in the preference and follows it while it lives, so
    // two open pictures cannot disagree about what a drag means.
    // The value is process-wide, so this case puts it back where it found it.
    const auto previous = CameraManipulator::preferredMode();
    struct Restore {
        CameraManipulator::Mode mode;
        ~Restore()
        {
            CameraManipulator::setPreferredMode(mode);
        }
    } restore{ previous };

    CameraManipulator::setPreferredMode(CameraManipulator::Mode::Trackball);

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 5.0, 0.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get());
    EXPECT_EQ(manip.mode(), CameraManipulator::Mode::Trackball) << "a new manipulator starts in the preference";

    CameraManipulator::setPreferredMode(CameraManipulator::Mode::FirstPerson);
    EXPECT_EQ(manip.mode(), CameraManipulator::Mode::FirstPerson) << "a live manipulator follows the preference";

    // Writing the value the process already has raises nothing: that is what keeps a host's two-way persistence link
    // (configuration -> preference -> configuration) from echoing.
    int raised = 0;
    auto subscription = CameraManipulator::preferredModeChanged().connect([&raised](CameraManipulator::Mode) { ++raised; });
    CameraManipulator::setPreferredMode(CameraManipulator::Mode::FirstPerson);
    EXPECT_EQ(raised, 0) << "a no-op write is not a change";
    CameraManipulator::setPreferredMode(CameraManipulator::Mode::Orbit);
    EXPECT_EQ(raised, 1) << "a real change is raised once";
    EXPECT_EQ(manip.mode(), CameraManipulator::Mode::Orbit);
}

TEST(CameraManipulatorTest, ATopViewFitPreservesTheCamerasUp)
{
    // The default camera looks straight down with up +Y. A fit must not turn
    // that picture 180 degrees: at the pole the azimuth is read from the up
    // (syncFromCamera), and the level frame then has the same up.
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(0, 0, 0), nullptr, u8"tri"));
    OrbitCameraManipulator manip(cam.get(), &scene);

    ASSERT_TRUE(manip.fitToScreen());
    EXPECT_GT(cam->up().y, 0.99) << "the fitted top view keeps the camera's +Y up";
    const Vec3d fwd = (cam->target() - cam->eye()).normalized();
    EXPECT_LT(fwd.z, -0.9999) << "the fit is still a top view";
}

TEST(CameraManipulatorTest, SetCenterFromScreenRecentersOnPick)
{
    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(0, 0, 0), nullptr, u8"tri"));

    auto cam = vn::make_shared<Camera>();
    // Camera target is behind the triangle; explicit re-centring should move
    // the orbit centre onto the picked surface point while the eye stays.
    const Vec3d eye(0, 0, 5);
    cam->lookAt(eye, Vec3d(0.3, 0.3, -6.0), Vec3d(0, 1, 0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    EXPECT_TRUE(manip.setCenterFromScreen(400.0, 300.0));
    // The centre snapped to the surface hit (on the z=0 plane), not the target.
    EXPECT_NEAR(manip.orbitCenter().z, 0.0, 1e-6);
    EXPECT_GT(manip.orbitCenter().x, 0.05);
    EXPECT_NEAR(cam->eye().x, eye.x, 1e-6);
    EXPECT_NEAR(cam->eye().y, eye.y, 1e-6);
    EXPECT_NEAR(cam->eye().z, eye.z, 1e-6);
}

TEST(CameraManipulatorTest, DollyClampsAtMinOrbitDistance)
{
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 10), Vec3d(0, 0, 0), Vec3d(0, 1, 0));

    OrbitCameraManipulator manip(cam.get());
    manip.setMinOrbitDistance(2.0);
    manip.dolly(1e-6);
    EXPECT_NEAR(manip.orbitDistance(), 2.0, 1e-6);
    EXPECT_NEAR((cam->eye() - cam->target()).length(), manip.orbitDistance(), 1e-6);
}

TEST(CameraManipulatorTest, TheDefaultOrbitFloorIsAConstant)
{
    // The default floor is the near-plane floor the clip policy can still state (1.2e-4), not a fraction of whatever
    // near plane the last view had: a distance below the old `1.2 x near` floor is honoured, and a huge zoom-in lands
    // on the same constant floor from every starting distance.
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 100.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    cam->setPerspective(60.0, 0.1, 1000.0);
    OrbitCameraManipulator manip(cam.get());

    manip.setOrbitDistance(0.05);
    EXPECT_NEAR(manip.orbitDistance(), 0.05, 1e-12) << "a direct distance below the old 1.2 x near floor must hold";

    manip.dolly(1e-9);
    EXPECT_NEAR(manip.orbitDistance(), 1.2e-4, 1e-9) << "a huge zoom-in lands on the constant floor";
}

TEST(CameraManipulatorTest, WheelZoomsByARatioAndNotByALength)
{
    // ONE NOTCH IS A RATIO, NOT A LENGTH: the wheel multiplies the eye-to-centre distance, so the world step shrinks
    // with the picture and one notch is the same scale change at every zoom level. It used to move the eye by a
    // fraction of a distance the wheel itself never changed - a constant world length that could not ease.
    struct Notch {
        double ratio;  // Orbit distance after / before.
        double travel; // World units the eye moved.
    };

    const auto one_notch = [](double orbit) -> Notch {
        auto cam = vn::make_shared<Camera>();
        // 30 deg above the horizon in a Z-up world: a basis the spherical model carries without the pole.
        cam->lookAt(Vec3d(0.0, orbit * 0.86602540378443865, orbit * 0.5), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
        cam->setPerspective(60.0, 0.1, 1000.0);
        EXPECT_TRUE(cam->fieldOfView().has_value());
        EXPECT_NEAR(cam->fieldOfView().value(), 60.0, 1e-12);

        OrbitCameraManipulator manip(cam.get()); // no scene: nothing is picked, so no anchor sits on the ray
        const Vec3d            eye0 = cam->eye();

        vn::windowing::ScrollEvent scroll; // one notch toward the user: zoom in
        scroll.deltaY = 1.0;
        manip.onScroll(scroll);

        EXPECT_NEAR((cam->eye() - cam->target()).length(), manip.orbitDistance(), 1e-9) << "the radius the manipulator reports is the one the camera holds";
        return { manip.orbitDistance() / orbit, (cam->eye() - eye0).length() };
    };

    const Notch ten    = one_notch(10.0);
    const Notch twenty = one_notch(20.0);
    EXPECT_LT(ten.ratio, 1.0);
    EXPECT_NEAR(twenty.ratio, ten.ratio, 1e-12) << "the same ratio per notch at every scale";
    EXPECT_NEAR(twenty.travel, 2.0 * ten.travel, 1e-9) << "and the world step is proportional to the scale";
}

TEST(CameraManipulatorTest, TheWheelStillZoomsWhenTheContentSitsFarFromTheOrigin)
{
    // THE REPORTED CRASH: the wheel resolves its anchor through Camera::screenToWorldRay, and with the camera at
    // ~1e18 world coordinates the ray came back empty and `.value()` threw out of the scroll handler.
    auto        cam = vn::make_shared<Camera>();
    const Vec3d centre(1.0e18, 0.0, 0.0);
    cam->setPerspective(45.0, 1.0, 10000.0);
    cam->setAspect(1.5);
    cam->lookAt(centre + Vec3d(0.0, 0.0, 100.0), centre, Vec3d(0.0, 1.0, 0.0));

    Scene                  scene;
    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });
    const double before = manip.orbitDistance();

    vn::windowing::ScrollEvent scroll;
    scroll.deltaY = 1.0; // one notch toward the user: zoom in
    scroll.x      = 400.0;
    scroll.y      = 300.0;
    EXPECT_NO_THROW(manip.onScroll(scroll));
    EXPECT_LT(manip.orbitDistance(), before);
    EXPECT_NEAR((cam->eye() - cam->target()).length(), manip.orbitDistance(), 1e-9);
}

TEST(CameraManipulatorTest, WheelKeepsThePickedPointWhereItWasUnlessDollyToCursorIsOff)
{
    // The pointer names a pixel whose ray meets the model OFF the view axis, so "the picked point keeps its screen
    // position" is a statement with content: the zoom slides the orbit centre by exactly the amount that holds it.
    struct Notch {
        double before_x, before_y; // Anchor's picture offset (x / depth, y / depth) before the notch.
        double after_x, after_y;
    };

    const auto picture_offset = [](const Camera& cam, const Vec3d& p, double& x, double& y) {
        const Vec3d  eye   = cam.eye();
        const Vec3d  fwd   = (cam.target() - eye).normalized();
        const Vec3d  right = fwd.cross(cam.up()).normalized();
        const Vec3d  up    = right.cross(fwd).normalized();
        const Vec3d  d     = p - eye;
        const double depth = d.dot(fwd);
        x                  = d.dot(right) / depth;
        y                  = d.dot(up) / depth;
    };

    const auto notch_at = [&](bool dolly_to_cursor) -> Notch {
        Scene scene;
        scene.setRoot(makeTriangleNode(Vec3d(1.4, 0.0, 0.0), nullptr, u8"tri"));

        auto        cam = vn::make_shared<Camera>();
        const Vec3d eye(0.0, 0.0, 5.0);
        cam->lookAt(eye, Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
        cam->setPerspective(60.0, 0.1, 1000.0);

        OrbitCameraManipulator manip(cam.get(), &scene);
        manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });
        manip.setDollyToCursor(dolly_to_cursor);

        // The wheel event names the pixel it turned at, and that pixel is the point the zoom aims at.
        vn::windowing::ScrollEvent scroll;
        scroll.deltaY = 1.0;
        scroll.x      = 600.0;
        scroll.y      = 250.0;

        const std::optional<Vec3d> anchor = manip.pickAt(scroll.x, scroll.y);
        EXPECT_TRUE(anchor.has_value()) << "the fixture's triangle must cover the chosen pixel";
        Notch notch{};
        picture_offset(*cam, *anchor, notch.before_x, notch.before_y);
        manip.onScroll(scroll);
        picture_offset(*cam, *anchor, notch.after_x, notch.after_y);
        return notch;
    };

    const Notch held = notch_at(true);
    const Notch free = notch_at(false);

    // The fixture is meaningful: the picked point is off the view axis, so the two answers differ.
    EXPECT_GT(std::hypot(held.before_x, held.before_y), 0.05);
    // On (the documented default): the picked point keeps its picture position.
    EXPECT_NEAR(held.after_x, held.before_x, 1e-9);
    EXPECT_NEAR(held.after_y, held.before_y, 1e-9);
    // Off: the zoom changes the scale only, so the point under the cursor travels with the picture.
    EXPECT_GT(std::abs(free.after_x - free.before_x), 1e-3);
}

TEST(CameraManipulatorTest, WheelZoomAboutThePickedPointNeverStopsAtTheSurface)
{
    // THE REPORTED FAILURE: with the cursor resting on a model the wheel dead-ended after a few notches - the zoom
    // refused every step once the picked point reached the fitted near plane. Now the picked point IS the zoom's
    // focus: its pixel stays and its depth scales by the wheel factor at every notch (one ratio at any depth), and when
    // a step would carry it into the near plane the pin drops and the eye dollies THROUGH the surface; the minimum
    // orbit distance is the only place the zoom stops.
    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(1.4, 0.0, 0.0), nullptr, u8"sheet"));

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, -5.0), Vec3d(0.0, 1.0, 0.0)); // the orbit centre sits behind the sheet
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    vn::windowing::ScrollEvent scroll; // one notch toward the user: zoom in
    scroll.deltaY = 1.0;
    scroll.x      = 600.0;
    scroll.y      = 250.0;

    const std::optional<Vec3d> picked = manip.pickAt(scroll.x, scroll.y);
    ASSERT_TRUE(picked.has_value());
    const Vec3d anchor = *picked;
    ASSERT_NEAR(anchor.z, 0.0, 1e-9) << "the fixture's picked point must lie on the sheet";

    const double factor = 1.0 / 1.15; // the factor one wheel notch asks dolly() for
    const auto   depth  = [&]() { return (anchor - cam->eye()).dot((cam->target() - cam->eye()).normalized()); };
    const auto   pixel  = [&]() { return projectToPixels(*cam, anchor, 800.0, 600.0); };
    const auto [px0, py0] = pixel();

    double last_depth = depth();
    int    pinned     = 0;
    for (int notch = 0; notch < 130; ++notch) {
        const double before            = manip.orbitDistance();
        const bool   anchor_in_picture = last_depth * factor > cam->nearPlane();
        manip.onScroll(scroll);
        const double after = manip.orbitDistance();
        if (before > 1.3e-4) {
            ASSERT_LT(after, before) << "the wheel must keep zooming in on the model (notch " << notch << ")";
        }
        else {
            EXPECT_NEAR(after, 1.2e-4, 1e-6) << "the minimum orbit distance is the only stop";
        }
        if (anchor_in_picture) {
            ++pinned;
            // Pinned: the picked point keeps its pixel and its depth scales by the wheel factor.
            EXPECT_NEAR(depth(), last_depth * factor, 1e-9 * std::max(1.0, last_depth));
            const auto [px, py] = pixel();
            EXPECT_NEAR(px, px0, 1e-6);
            EXPECT_NEAR(py, py0, 1e-6);
        }
        last_depth = depth();
    }
    EXPECT_GT(pinned, 20) << "the old rule stopped after a handful of notches at the fitted near plane";
    EXPECT_LT(cam->eye().z, 0.0) << "the eye passed THROUGH the picked surface (the sheet lies on z = 0)";
    EXPECT_NEAR(manip.orbitDistance(), 1.2e-4, 1e-6) << "the zoom reached the minimum orbit distance";
    EXPECT_NEAR(cam->nearPlane(), 1e-4, 1e-9) << "the clip range follows the zoom: the near plane scaled with the view";
}

TEST(CameraManipulatorTest, WheelZoomReachesAPickedPointBeyondTheOrbitCentre)
{
    // MULTI-MODEL: the picked point can lie BEYOND the orbit centre (another part behind the pivot). The zoom is still
    // about the point - its pixel stays and its depth scales by the wheel factor - and the orbit distance scales with
    // it about the point, so the whole rig converges on the point and the zoom reaches it instead of stopping at the
    // centre. Zooming back out retraces the steps exactly.
    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(4.0, 1.0, -10.0), nullptr, u8"far-sheet")); // the sheet lies on z = -10

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0)); // orbit centre 5 ahead, the sheet 15
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    vn::windowing::ScrollEvent scroll; // one notch toward the user: zoom in
    scroll.deltaY = 1.0;
    scroll.x      = 600.0;
    scroll.y      = 250.0;

    const std::optional<Vec3d> picked = manip.pickAt(scroll.x, scroll.y);
    ASSERT_TRUE(picked.has_value());
    const Vec3d anchor = *picked;
    ASSERT_NEAR(anchor.z, -10.0, 1e-9) << "the fixture's picked point must lie on the far sheet";

    const double factor = 1.0 / 1.15;
    const auto   depth  = [&]() { return (anchor - cam->eye()).dot((cam->target() - cam->eye()).normalized()); };
    const auto   pixel  = [&]() { return projectToPixels(*cam, anchor, 800.0, 600.0); };
    const auto [px0, py0] = pixel();

    const double d0    = manip.orbitDistance();
    double       last  = depth();
    for (int notch = 0; notch < 40; ++notch) {
        const double before = manip.orbitDistance();
        manip.onScroll(scroll);
        EXPECT_NEAR(manip.orbitDistance(), before * factor, 1e-9 * before) << "the rig scales about the picked point";
        EXPECT_NEAR(depth(), last * factor, 1e-9 * std::max(1.0, last)) << "the picked depth scales by the factor";
        const auto [px, py] = pixel();
        EXPECT_NEAR(px, px0, 1e-6);
        EXPECT_NEAR(py, py0, 1e-6);
        last = depth();
    }
    EXPECT_LT(last, 0.5) << "the eye reached the point beyond the original orbit centre";
    EXPECT_GT(d0, 4.9);

    // Zooming out about the same point retraces the steps: the same factor, the inverse each notch.
    scroll.deltaY = -1.0;
    for (int notch = 0; notch < 40; ++notch) {
        manip.onScroll(scroll);
    }
    EXPECT_NEAR(manip.orbitDistance(), d0, 1e-6);
    EXPECT_NEAR(depth(), 15.0, 1e-6);
}

TEST(CameraManipulatorTest, TheWheelIsOneFactorInBothProjections)
{
    // ONE WHEEL FACTOR, TWO PROJECTIONS: a perspective picture multiplies its eye-to-centre distance by it, a parallel
    // picture multiplies its WINDOW by it, and the eye of a parallel picture does not move at all - its position along
    // the view axis changes nothing the picture shows (it is a clipping placement, see dolly's contract).
    struct Reading {
        double ratio      = 1.0; // The picture's scale after / before.
        double eye_travel = 0.0;
    };

    const auto one_notch = [](bool orthographic) -> Reading {
        auto cam = vn::make_shared<Camera>();
        cam->lookAt(Vec3d(0.0, 8.6602540378443865, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
        if (orthographic) {
            cam->setOrthographic(-4.0, 4.0, -3.0, 3.0, 0.1, 100.0);
        }
        else {
            cam->setPerspective(60.0, 0.1, 1000.0);
        }

        OrbitCameraManipulator manip(cam.get()); // no scene: nothing is picked, so the wheel slides nothing
        const Vec3d  eye0   = cam->eye();
        const double scale0 = orthographic ? cam->orthographicWindow().value().height() : manip.orbitDistance();

        vn::windowing::ScrollEvent scroll; // one notch toward the user: zoom in
        scroll.deltaY = 1.0;
        manip.onScroll(scroll);

        if (orthographic) {
            const Camera::OrthographicWindow window = cam->orthographicWindow().value();
            EXPECT_NEAR(window.width() / window.height(), 8.0 / 6.0, 1e-12)
                << "a zoom scales both axes: the window keeps the shape it had";
        }
        const double scale1 = orthographic ? cam->orthographicWindow().value().height() : manip.orbitDistance();
        return { scale1 / scale0, (cam->eye() - eye0).length() };
    };

    const Reading perspective = one_notch(false);
    const Reading parallel    = one_notch(true);

    EXPECT_LT(perspective.ratio, 1.0);
    EXPECT_NEAR(parallel.ratio, perspective.ratio, 1e-12) << "one wheel factor, both projections";
    EXPECT_GT(perspective.eye_travel, 0.0) << "a perspective zoom moves the eye";
    EXPECT_NEAR(parallel.eye_travel, 0.0, 1e-12) << "a parallel picture does not care where the eye is";
}

TEST(CameraManipulatorTest, AnAuthoredOffCentreOrthographicWindowSurvivesGestures)
{
    // An off-centre window is a legal picture (a tiled view, one eye of a stereo pair, a shifted shadow frustum) and the
    // camera keeps all four bounds on purpose. The manipulator used to rewrite it from the eye distance and the field of
    // view on EVERY gesture, so the first one erased it; the window is now only written where the user changes it.
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    cam->setOrthographic(-2.0, 6.0, -1.0, 3.0, 0.1, 100.0);

    OrbitCameraManipulator manip(cam.get());
    manip.setOrbitDistance(25.0);
    manip.orbit(0.4, 0.2);
    manip.pan(60.0, -20.0);

    const std::optional<Camera::OrthographicWindow> window = cam->orthographicWindow();
    ASSERT_TRUE(window.has_value());
    EXPECT_DOUBLE_EQ(window->left, -2.0);
    EXPECT_DOUBLE_EQ(window->right, 6.0);
    EXPECT_DOUBLE_EQ(window->bottom, -1.0);
    EXPECT_DOUBLE_EQ(window->top, 3.0);
}

TEST(CameraManipulatorTest, AnOrthographicPanMovesThePictureAtTheWindowsOwnScale)
{
    // A parallel picture's scale is its WINDOW, so a pan reads the window's height over the picture's pixel height -
    // not the eye distance, and not a field of view an orthographic camera does not have. A drag of one picture height
    // moves the orbit centre by exactly the window's height, whatever the eye distance says.
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    cam->setOrthographic(-2.0, 6.0, -1.0, 3.0, 0.1, 100.0); // height 4, authored off centre
    cam->setAspect(800.0 / 600.0);

    OrbitCameraManipulator manip(cam.get());
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    const Vec3d before = manip.orbitCenter();
    const Vec3d up     = cam->up().normalized();
    manip.pan(0.0, 600.0); // one picture height, downward

    const Vec3d moved = manip.orbitCenter() - before;
    EXPECT_NEAR(moved.length(), 4.0, 1e-9) << "one picture height of drag is one window height of world";
    EXPECT_NEAR(moved.normalized().dot(up), 1.0, 1e-9);
    EXPECT_NEAR(cam->orthographicWindow().value().height(), 4.0, 1e-12) << "a pan moves the picture, it does not rescale it";
}

TEST(CameraManipulatorTest, AFirstPersonLookTurnsAboutTheEye)
{
    // The first-person drag is a LOOK, not an orbit: the eye stays where it is and the view direction turns. Orbiting
    // the centre would carry the eye along an arc of the orbit radius (a 0.5 rad look on a 10 unit radius moves it
    // about 5 units), which is the turntable, not a walkthrough.
    auto        cam = vn::make_shared<Camera>();
    const Vec3d eye(8.0, 0.0, 6.0);
    cam->lookAt(eye, Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get());
    manip.setMode(CameraManipulator::Mode::FirstPerson);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = 400.0;
    press.y       = 300.0;
    press.pressed = true;
    manip.onMousePress(press);

    const Vec3d forward0 = (cam->target() - eye).normalized();

    vn::windowing::MouseEvent move;
    move.pressed = true;
    move.x       = 450.0;
    move.y       = 300.0;
    manip.onMouseMove(move);

    EXPECT_NEAR((cam->eye() - eye).length(), 0.0, 1e-9) << "a look does not carry the eye";
    const Vec3d forward1 = (cam->target() - cam->eye()).normalized();
    EXPECT_LT(forward1.dot(forward0), 0.999) << "the view turned";
    EXPECT_NEAR((cam->target() - cam->eye()).length(), manip.orbitDistance(), 1e-9)
        << "the target stays at the orbit distance, so the orbit state stays meaningful";
}

TEST(CameraManipulatorTest, AFirstPersonArrowKeyLooksAboutTheEyeWithoutTravelling)
{
    // A look is ONE verb (`look()`), whichever device asks for it: the left-drag and the arrow keys both turn the view
    // about the EYE. The arrows used to call `orbit()` - the turntable's verb - so the keyboard carried the eye round
    // an arc of the orbit radius while the mouse in the same mode looked, and the design page said the arrows travel:
    // one mode, three answers.
    auto        cam = vn::make_shared<Camera>();
    const Vec3d eye(8.0, 0.0, 6.0);
    cam->lookAt(eye, Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get());
    manip.setMode(CameraManipulator::Mode::FirstPerson);

    const auto press = [&manip](vn::windowing::KeyCode code) {
        vn::windowing::KeyEvent key;
        key.code    = code;
        key.pressed = true;
        manip.onKeyDown(key);
    };
    const auto forward = [&cam] { return (cam->target() - cam->eye()).normalized(); };

    const Vec3d forward0 = forward();
    press(vn::windowing::KeyCode::Left);
    EXPECT_NEAR((cam->eye() - eye).length(), 0.0, 1e-9) << "an arrow key does not travel the eye";
    EXPECT_LT(forward().dot(forward0), 0.9999) << "the view turned";
    EXPECT_NEAR((cam->target() - cam->eye()).length(), manip.orbitDistance(), 1e-9)
        << "the target stays at the orbit distance, so the orbit state stays meaningful";

    press(vn::windowing::KeyCode::Right);
    EXPECT_NEAR(forward().dot(forward0), 1.0, 1e-9) << "left and right are opposite steps of one turn";
    EXPECT_NEAR((cam->eye() - eye).length(), 0.0, 1e-9);

    press(vn::windowing::KeyCode::Up);
    EXPECT_GT(forward().z, forward0.z) << "the up arrow looks up";
    EXPECT_NEAR((cam->eye() - eye).length(), 0.0, 1e-9) << "looking up does not lift the eye either";

    press(vn::windowing::KeyCode::Down);
    EXPECT_NEAR(forward().dot(forward0), 1.0, 1e-9) << "up and down are opposite steps of one turn";
    EXPECT_NEAR((cam->eye() - eye).length(), 0.0, 1e-9);
}

TEST(CameraManipulatorTest, AnOrthographicFitToScreenSizesTheWindowToTheScene)
{
    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    const Aabbd  box    = scene.boundingBox();
    const double radius = (box.size() * 0.5).length();

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 10), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam->setOrthographic(-1.0, 1.0, -1.0, 1.0, 0.1, 1000.0);
    cam->setAspect(1.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    ASSERT_TRUE(manip.fitToScreen());

    // The picture's extent covers the scene's bounding sphere with the fit's margin...
    const std::optional<Camera::OrthographicWindow> window = cam->orthographicWindow();
    ASSERT_TRUE(window.has_value());
    EXPECT_GE(window->height() * 0.5, radius * 1.14);
    EXPECT_GE(window->width() * 0.5, radius * 1.14);
    // ... and the eye sits outside the content, because what is behind the near plane is clipped.
    EXPECT_GT(manip.orbitDistance(), radius * 1.05);
}

TEST(CameraManipulatorTest, FitToScreenFramesScene)
{
    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    const Aabbd box = scene.boundingBox();

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 10), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);
    EXPECT_TRUE(manip.fitToScreen());
    EXPECT_NEAR(manip.orbitCenter().x, box.center().x, 1e-6);
    EXPECT_NEAR(manip.orbitCenter().y, box.center().y, 1e-6);
    EXPECT_NEAR(manip.orbitCenter().z, box.center().z, 1e-6);
    const double half_diag = (box.size() * 0.5).length();
    EXPECT_GT(manip.orbitDistance(), half_diag);
    EXPECT_NEAR((cam->eye() - cam->target()).length(), manip.orbitDistance(), 1e-6);
}

TEST(CameraManipulatorTest, FittingABoxFramesThatBoxNotTheScene)
{
    Scene scene;
    scene.setRoot(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 10), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam->setPerspective(60.0, 0.1, 1000.0);

    OrbitCameraManipulator manip(cam.get(), &scene);

    // A box 100 units across, centred 80 to the right: the fit must centre on IT and back off to hold it - the
    // scene's own little triangle is not what the caller asked to see.
    const Aabbd box(vn::math::Point3d(60.0, -50.0, -50.0), vn::math::Point3d(100.0, 50.0, 50.0));
    ASSERT_TRUE(manip.fitToBox(box));
    EXPECT_NEAR(manip.orbitCenter().x, 80.0, 1e-6);
    EXPECT_NEAR(manip.orbitCenter().y, 0.0, 1e-6);
    EXPECT_GT(manip.orbitDistance(), 50.0) << "the box's bounding-sphere radius is ~87";
    EXPECT_NEAR((cam->eye() - cam->target()).length(), manip.orbitDistance(), 1e-6);

    // An invalid box is refused and leaves the view where it was.
    const double distance = manip.orbitDistance();
    EXPECT_FALSE(manip.fitToBox(Aabbd::empty()));
    EXPECT_NEAR(manip.orbitDistance(), distance, 1e-9);
}

TEST(CameraManipulatorTest, AFitKeepsTheCamerasDirectionAndRoll)
{
    // FRAMING IS NOT A VIEW CHANGE: the fit moves the orbit centre and the eye distance and leaves the camera's
    // direction and up exactly as the user left them - a trackball's roll is part of that view. The old fit levelled
    // the picture, which read as "fit to window changed my view".
    auto cam = vn::make_shared<Camera>();
    const Vec3d rolled_up{ 0.0, 0.5, std::sqrt(3.0) * 0.5 }; // the level +Z up turned 30 degrees about the view axis
    cam->lookAt(Vec3d(10.0, 0.0, 0.0), Vec3d(0.0, 0.0, 0.0), rolled_up);
    cam->setPerspective(60.0, 0.1, 1000.0);

    Scene                  scene;
    OrbitCameraManipulator manip(cam.get(), &scene);

    const Vec3d forward_before = (cam->target() - cam->eye()).normalized();
    const Vec3d up_before      = cam->up().normalized();

    const Aabbd box(vn::math::Point3d(-5.0, -5.0, -5.0), vn::math::Point3d(15.0, 5.0, 5.0));
    ASSERT_TRUE(manip.fitToBox(box));

    EXPECT_NEAR((cam->target() - cam->eye()).normalized().dot(forward_before), 1.0, 1e-9)
        << "the fit moved the eye, not what it looks along";
    EXPECT_NEAR(cam->up().normalized().dot(up_before), 1.0, 1e-9)
        << "the fit must keep the picture's up: a trackball's roll is the user's view";
    EXPECT_NEAR(manip.orbitCenter().x, 5.0, 1e-6) << "the fit still centres on the box";
}

TEST(CameraManipulatorTest, AFitFramesTheSameWayInEveryModeAndOnlyTheTurntableLevels)
{
    // THE FIT IS MODE-BLIND: it never reads the metaphor, so it must frame the same picture in all three. The MODE
    // decides what a DRAG does, and the turntable's "level horizon" is the drag's promise - one orbit() step after a
    // fit levels the picture again, which is the division of labour design P8 states.
    const Vec3d rolled_up{ 0.0, 0.5, std::sqrt(3.0) * 0.5 }; // level +Z up turned 30 degrees about the view axis
    const Aabbd box(vn::math::Point3d(-5.0, -5.0, -5.0), vn::math::Point3d(15.0, 5.0, 5.0));

    for (const auto mode : { CameraManipulator::Mode::Orbit, CameraManipulator::Mode::FirstPerson, CameraManipulator::Mode::Trackball }) {
        auto cam = vn::make_shared<Camera>();
        cam->lookAt(Vec3d(10.0, 0.0, 0.0), Vec3d(0.0, 0.0, 0.0), rolled_up);
        cam->setPerspective(60.0, 0.1, 1000.0);

        Scene                  scene;
        OrbitCameraManipulator manip(cam.get(), &scene);
        manip.setMode(mode);

        const Vec3d forward_before = (cam->target() - cam->eye()).normalized();
        const Vec3d up_before      = cam->up().normalized();

        ASSERT_TRUE(manip.fitToBox(box)) << "mode " << static_cast<int>(mode);
        EXPECT_NEAR((cam->target() - cam->eye()).normalized().dot(forward_before), 1.0, 1e-9)
            << "the fit looks along the same direction in mode " << static_cast<int>(mode);
        EXPECT_NEAR(cam->up().normalized().dot(up_before), 1.0, 1e-9)
            << "the fit keeps the picture's up in mode " << static_cast<int>(mode);
        EXPECT_NEAR(manip.orbitCenter().x, 5.0, 1e-6) << "mode " << static_cast<int>(mode);
    }

    // ...and the turntable is still the turntable: its NEXT rotate levels the horizon, where the mode says it does.
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(10.0, 0.0, 0.0), Vec3d(0.0, 0.0, 0.0), rolled_up);
    cam->setPerspective(60.0, 0.1, 1000.0);

    Scene                  scene;
    OrbitCameraManipulator manip(cam.get(), &scene);
    manip.setMode(CameraManipulator::Mode::Orbit);
    ASSERT_TRUE(manip.fitToBox(box));
    manip.orbit(0.2, 0.1);

    const Vec3d world_up{ 0.0, 0.0, 1.0 };
    const Vec3d fwd   = (cam->target() - cam->eye()).normalized();
    const Vec3d level = (world_up - fwd * fwd.dot(world_up)).normalized();
    EXPECT_NEAR(cam->up().normalized().dot(level), 1.0, 1e-9) << "an Orbit drag is what levels the horizon";
}

TEST(CameraManipulatorTest, TheInteractionShapeIsTheCameraPictureNotThePane)
{
    // ONE CAMERA, ONE PICTURE SHAPE (see Camera): the interaction works in the shape of the picture the user is
    // pointing at - gains, framing, and the orthographic window - and that shape is the camera's, the same number
    // the projection and the picking ray use. A manipulator that kept its own copy of the last resize would let
    // the two drift; what it keeps from a resize is the PIXEL extent (below), which is a different fact.
    auto cam = vn::make_shared<Camera>();
    cam->setOrthographic(-1.0, 1.0, -1.0, 1.0, 0.1, 100.0);

    Scene                  scene;
    OrbitCameraManipulator manip(cam.get(), &scene);

    // A 4:3 pane, and a 2:1 camera: the window is the CAMERA's shape (the interaction would otherwise frame for a
    // picture nobody is looking at).
    cam->setAspect(2.0);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });
    const std::optional<Camera::OrthographicWindow> wide = cam->orthographicWindow();
    ASSERT_TRUE(wide.has_value());
    EXPECT_DOUBLE_EQ(wide->width(), 2.0 * wide->height());

    // The camera is given another shape: the window follows it, and the pane is not consulted.
    cam->setAspect(3.0);
    manip.onResize(vn::windowing::ResizeEvent{ 800, 600 });
    const std::optional<Camera::OrthographicWindow> wider = cam->orthographicWindow();
    ASSERT_TRUE(wider.has_value());
    EXPECT_DOUBLE_EQ(wider->width(), 3.0 * wider->height());
}

TEST(CameraManipulatorTest, HomeRestoresInitialView)
{
    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 10), Vec3d(0, 0, 0), Vec3d(0, 1, 0));

    OrbitCameraManipulator manip(cam.get());
    manip.orbit(1.1, -0.4);
    manip.dolly(0.4);
    manip.home();

    EXPECT_NEAR(cam->target().x, 0.0, 1e-6);
    EXPECT_NEAR(cam->target().y, 0.0, 1e-6);
    EXPECT_NEAR(cam->target().z, 0.0, 1e-6);
    EXPECT_NEAR(manip.orbitDistance(), 10.0, 1e-6);
    EXPECT_NEAR(cam->eye().x, 0.0, 1e-6);
    EXPECT_NEAR(cam->eye().y, 0.0, 1e-6);
    EXPECT_NEAR(cam->eye().z, 10.0, 1e-6);
}

// ============ RayIntersection ============

TEST(RayIntersectionTest, HitsTriangle)
{
    auto geom = geometryOf(*makeUnitTriangle());

    vn::geom::spatial::Rayd ray(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0, 0, -1));
    RayIntersectionResult   result = RayIntersection::intersect(ray, geom, Mat4d());
    EXPECT_TRUE(result.hit);
    EXPECT_NEAR(result.distance, 1.0, 1e-6);
    EXPECT_NEAR(result.point.x, 0.25, 1e-6);
    EXPECT_NEAR(result.point.y, 0.25, 1e-6);
    // Normal of CCW triangle in XY plane points +Z.
    EXPECT_NEAR(result.normal.z, 1.0, 1e-6);
}

TEST(RayIntersectionTest, AMirroredPlacementKeepsTheAuthoredNormal)
{
    auto geom = geometryOf(*makeUnitTriangle());

    // A reflection in X maps the authored triangle to the negative-X half; the ray is aimed at the image.
    Mat4d mirror;
    mirror(0, 0) = -1.0;
    vn::geom::spatial::Rayd ray(vn::math::Point3d(-0.25, 0.25, 1.0), Vec3d(0, 0, -1));
    const RayIntersectionResult result = RayIntersection::intersect(ray, geom, mirror);
    ASSERT_TRUE(result.hit);
    EXPECT_NEAR(result.normal.z, 1.0, 1e-6) << "the authored front normal transforms covariantly through a mirror";
}

TEST(RayIntersectionTest, MissesTriangle)
{
    auto geom = geometryOf(*makeUnitTriangle());

    // vn::geom::spatial::Rayd aimed outside the triangle.
    vn::geom::spatial::Rayd ray(vn::math::Point3d(5, 5, 1), Vec3d(0, 0, -1));
    RayIntersectionResult   result = RayIntersection::intersect(ray, geom, Mat4d());
    EXPECT_FALSE(result.hit);
}

TEST(RayIntersectionTest, AStripAndAFanAreSurfacesToo)
{
    // The three triangle topologies differ only in WHICH triples they form, so picking must walk all of them: a
    // strip or a fan is just as much a surface as a list. The winding matters here too - a strip reverses it on
    // every other triangle, and the reported normal must be the one the GPU would rasterise.
    const auto make_mesh = [](Topology topology, std::vector<float> positions, std::vector<std::uint32_t> indices) {
        auto geometry = vn::make_shared<Geometry>();
        geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));
        auto arena = vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices));
        geometry->clearPrimitives();
        Primitive primitive;
        primitive.topology = topology;
        primitive.indices  = Primitive::IndexSpan::slice(arena, 0U, arena->size());
        geometry->addPrimitive(primitive);
        return geometry;
    };

    // A strip covers the same quad as a list, with four vertices instead of six.
    const auto strip = make_mesh(Topology::TriangleStrip, { -1.0F, -1.0F, 0.0F, 1.0F, -1.0F, 0.0F, -1.0F, 1.0F, 0.0F, 1.0F, 1.0F, 0.0F }, { 0U, 1U, 2U, 3U });
    // The count a consumer reads for its "is this worth a tree?" decision is the count the walk produces.
    EXPECT_EQ(strip->triangleCount(0), 2U) << "four strip corners make two triangles";
    const vn::geom::spatial::Rayd ray(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0.0, 0.0, -1.0));
    const RayIntersectionResult   strip_hit = RayIntersection::intersect(ray, strip, Mat4d());
    EXPECT_TRUE(strip_hit.hit) << "两条三角形都应该被走到";
    EXPECT_NEAR(strip_hit.normal.z, 1.0, 1e-6) << "strip 的奇偶翻转必须体现在法线上";
    EXPECT_NEAR(strip_hit.point.z, 0.0, 1e-6);
    // The ordinal is the DRAW's triangle number, and it is the number a triangle tree stores as its primitive id:
    // pinning it here is what keeps "which triangle is number 1" in one place.
    EXPECT_EQ(strip_hit.triangleIndex, 1U) << "the second strip triangle is the one on the x + y > 0 side";

    const RayIntersectionResult strip_first =
        RayIntersection::intersect(vn::geom::spatial::Rayd(vn::math::Point3d(-0.25, -0.25, 1.0), Vec3d(0.0, 0.0, -1.0)), strip, Mat4d());
    EXPECT_TRUE(strip_first.hit);
    EXPECT_EQ(strip_first.triangleIndex, 0U) << "the first strip triangle keeps the authored winding";
    EXPECT_NEAR(strip_first.normal.z, 1.0, 1e-6);

    // A fan: one centre, then the rim in one consistent winding (a fan around a CORNER of a quad would author
    // the second triangle the other way round - the data's winding, which picking reports as it is).
    const auto                  fan     = make_mesh(Topology::TriangleFan,
                                                    { 0.0F, 0.0F, 0.0F, -1.0F, -1.0F, 0.0F, 1.0F, -1.0F, 0.0F, 1.0F, 1.0F, 0.0F, -1.0F, 1.0F, 0.0F },
                                                    { 0U, 1U, 2U, 3U, 4U });
    const RayIntersectionResult fan_hit = RayIntersection::intersect(ray, fan, Mat4d());
    EXPECT_TRUE(fan_hit.hit);
    EXPECT_NEAR(fan_hit.normal.z, 1.0, 1e-6);
    EXPECT_EQ(fan->triangleCount(0), 3U) << "five fan corners make three triangles around the centre";

    // A line or point primitive is not a surface, so it is never picked - the same answer as before the strip
    // and fan existed.
    EXPECT_FALSE(isTriangleTopology(Topology::Lines));
    EXPECT_FALSE(isTriangleTopology(Topology::LineStrip));
    EXPECT_FALSE(isTriangleTopology(Topology::Points));
    EXPECT_TRUE(isTriangleTopology(Topology::Triangles));
}

TEST(RayIntersectionTest, APreparedTreeChangesTheCostAndNotTheAnswer)
{
    // A grid large enough that "how many exact triangle tests did this pick run" says something: without a tree the
    // walk tests every triangle of the draw, with one it tests the candidates the tree hands out.
    const auto                    grid = makeGridGeometry(12u); // 288 triangles
    const vn::geom::spatial::Rayd ray(Point3d(0.25, 0.25, 1.0), Vec3d(0.0, 0.0, -1.0));

    const std::uint64_t         linear_before = grid->triangleTestCount();
    const RayIntersectionResult linear        = RayIntersection::intersect(ray, grid, Mat4d());
    const std::uint64_t         linear_tests  = grid->triangleTestCount() - linear_before;
    ASSERT_TRUE(linear.hit);
    EXPECT_EQ(linear.triangleIndex, 0u) << "the first authored triangle covers x + y < 1";
    EXPECT_EQ(linear_tests, 288u) << "without a tree the walk tests every triangle of the draw";
    EXPECT_EQ(grid->bvh(0), nullptr) << "a geometry builds no tree by itself: the pick falls back to the linear walk";

    // A leaf of four: this case is about the MECHANISM (a tree cuts the exact tests), and the engine's own default
    // leaf is deliberately coarse (64 primitives - see kPickTreeLeafSize), which on 288 triangles would put every
    // triangle the ray can reach in one or two leaves and hide the cut it is supposed to show.
    ASSERT_TRUE(grid->prepareBvh(0, vn::geom::spatial::BvhBuilder{}.leafSize(4u)));
    ASSERT_NE(grid->bvh(0), nullptr);

    const std::uint64_t         tree_before = grid->triangleTestCount();
    const RayIntersectionResult from_tree   = RayIntersection::intersect(ray, grid, Mat4d());
    const std::uint64_t         tree_tests  = grid->triangleTestCount() - tree_before;

    // The tree's primitive id IS the draw's triangle ordinal, so the two walks cannot report different triangles.
    EXPECT_TRUE(from_tree.hit);
    EXPECT_EQ(from_tree.triangleIndex, linear.triangleIndex);
    EXPECT_EQ(from_tree.primitiveIndex, linear.primitiveIndex);
    EXPECT_NEAR(from_tree.distance, linear.distance, 1e-9);
    EXPECT_NEAR(from_tree.point.x, linear.point.x, 1e-9);
    EXPECT_NEAR(from_tree.point.y, linear.point.y, 1e-9);
    EXPECT_NEAR(from_tree.normal.z, linear.normal.z, 1e-9);
    EXPECT_LT(tree_tests * 8u, linear_tests) << "the tree must cut the number of exact triangle tests";
}

TEST(RayIntersectionTest, APreparedTreeStillReportsEveryHit)
{
    // AllHits is the SET of hits, not the cheapest one: the tree may cull by the ray itself, but it may not prune by
    // distance the way a closest-hit search does. Two triangles stacked along -Z are pierced by one ray.
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ Vec3f(0.0f, 0.0f, 0.0f),
                         Vec3f(1.0f, 0.0f, 0.0f),
                         Vec3f(0.0f, 1.0f, 0.0f),
                         Vec3f(0.0f, 0.0f, -2.0f),
                         Vec3f(1.0f, 0.0f, -2.0f),
                         Vec3f(0.0f, 1.0f, -2.0f) });
    const auto                    geometry = geometryOf(*mesh);
    const vn::geom::spatial::Rayd ray(Point3d(0.25, 0.25, 1.0), Vec3d(0.0, 0.0, -1.0));

    const auto linear = RayIntersection::intersect(ray, geometry, Mat4d(), RayIntersection::Mode::AllHits);
    ASSERT_EQ(linear.size(), 2u) << "one triangle at z = 0, one at z = -2";

    ASSERT_TRUE(geometry->prepareBvh(0));
    const auto from_tree = RayIntersection::intersect(ray, geometry, Mat4d(), RayIntersection::Mode::AllHits);
    ASSERT_EQ(from_tree.size(), 2u) << "a tree may not prune an AllHits query";

    std::vector<std::size_t> linear_indices;
    std::vector<std::size_t> tree_indices;
    for (const RayIntersectionResult& hit : linear) {
        linear_indices.push_back(hit.triangleIndex);
    }
    for (const RayIntersectionResult& hit : from_tree) {
        tree_indices.push_back(hit.triangleIndex);
    }
    std::sort(linear_indices.begin(), linear_indices.end());
    std::sort(tree_indices.begin(), tree_indices.end());
    EXPECT_EQ(tree_indices, linear_indices) << "the same triangles, named by the same ordinals";
}

TEST(RayIntersectionTest, SceneQuery)
{
    auto scene = vn::make_shared<Scene>();
    auto node  = vn::make_shared<Group>();
    auto geom  = geometryOf(*makeUnitTriangle());
    geom->setName(u8"tri");
    node->addChild(geom);
    scene->setRoot(node);

    vn::geom::spatial::Rayd ray(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0, 0, -1));
    RayIntersectionResult   result = RayIntersection::intersectScene(ray, scene.get());
    EXPECT_TRUE(result.hit);
    EXPECT_EQ(result.geometry.get(), geom.get());
    EXPECT_EQ(result.instanceIndex, std::numeric_limits<std::uint32_t>::max());
}

namespace
{

/**
 * @brief A whole-instance stream holding @p count column-major identity matrices.
 *
 * @param count Instances to build.
 * @return Storage whose slices cover whole matrices.
 */
sptr<vn::Buffer<float>> identityInstances(std::size_t count)
{
    std::vector<float> values(count * static_cast<std::size_t>(kInstanceMatrixComponents), 0.0f);
    for (std::size_t instance = 0; instance < count; ++instance) {
        const std::size_t base = instance * static_cast<std::size_t>(kInstanceMatrixComponents);
        values[base + 0]       = 1.0f;
        values[base + 5]       = 1.0f;
        values[base + 10]      = 1.0f;
        values[base + 15]      = 1.0f;
    }
    return vn::make_shared<vn::Buffer<float>>(std::move(values));
}

} // namespace

TEST(PrimitiveInstancingTest, AnInstancedPrimitiveDrawsEveryPlacement)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  geom = geometryOf(*makeUnitTriangle());
    root->addChild(geom);

    sptr<vn::Buffer<float>> storage = identityInstances(2);
    {
        auto edit     = storage->edit();
        edit[16 + 12] = 2.0f; // the second instance translates by +2 in x (column 3, row 0)
    }
    geom->setInstanceTransforms(0U, vn::BufferSlice<float>::whole(storage));

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = scene.collectDrawItems(&cam);
    ASSERT_TRUE(commands != nullptr);
    ASSERT_EQ(commands->size(), 1u);
    EXPECT_EQ((*commands)[0].instance_count, 2u);
    EXPECT_EQ((*commands)[0].first_instance, 0u);
    EXPECT_EQ((*commands)[0].instance_transforms.size(), 32u);

    const Primitive* primitive = geom->primitive(0);
    ASSERT_NE(primitive, nullptr);
    ASSERT_TRUE(primitive->instanceMatrix(1).has_value());
    EXPECT_NEAR(primitive->instanceMatrix(1)->element(0, 3), 2.0, 1e-9);

    // The geometry's box is the union of both placements, not its uninstanced data box.
    const Aabbd box = geom->boundingBox();
    ASSERT_TRUE(box.isValid());
    EXPECT_NEAR(box.xmin, 0.0, 1e-9);
    EXPECT_NEAR(box.xmax, 3.0, 1e-9);
}

TEST(PrimitiveInstancingTest, TheInstanceCountIsTheDrawRangeAndCanChangeWithoutANewSlice)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  geom = geometryOf(*makeUnitTriangle());
    root->addChild(geom);

    sptr<vn::Buffer<float>> storage = identityInstances(3);
    geom->setInstanceTransforms(0U, vn::BufferSlice<float>::slice(storage, 16u, 16u));
    ASSERT_NE(geom->primitive(0), nullptr);
    EXPECT_EQ(geom->primitive(0)->firstInstance(), 1u);
    EXPECT_EQ(geom->primitive(0)->instanceCapacity(), 1u);

    geom->setInstanceCount(0U, 0u);
    Camera cam;
    setupLookAtCamera(cam);
    EXPECT_TRUE(scene.collectDrawItems(&cam)->empty());
    EXPECT_EQ(geom->primitive(0)->instanceCount(), 0u);

    geom->clearInstanceTransforms(0u);
    geom->setInstanceTransforms(0U, vn::BufferSlice<float>::slice(storage, 16u, 16u));
    geom->clearInstanceCount(0U);
    EXPECT_EQ(geom->primitive(0)->instanceCount(), 1u);
    const auto commands = scene.collectDrawItems(&cam);
    ASSERT_EQ(commands->size(), 1u);
    EXPECT_EQ((*commands)[0].first_instance, 1u);
    EXPECT_EQ((*commands)[0].instance_count, 1u);
}

TEST(PrimitiveInstancingTest, WithoutAStreamItIsAPlainDrawAndMalformedStreamsAreRefused)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  geom = geometryOf(*makeUnitTriangle());
    root->addChild(geom);

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = scene.collectDrawItems(&cam);
    ASSERT_EQ(commands->size(), 1u);
    EXPECT_EQ((*commands)[0].instance_count, 0u);
    ASSERT_NE(geom->primitive(0), nullptr);
    EXPECT_FALSE(geom->primitive(0)->hasInstances());

    // A slice that is not a whole number of matrices is refused, not floored into one.
    sptr<vn::Buffer<float>> storage = identityInstances(1);
    EXPECT_THROW(geom->setInstanceTransforms(0U, vn::BufferSlice<float>::slice(storage, 0u, 8u)), std::invalid_argument);
    EXPECT_FALSE(geom->primitive(0)->hasInstances());
    EXPECT_TRUE(scene.collectDrawItems(&cam)->size() == 1u);

    // A missing primitive is a caller error, not a silent no-op.
    EXPECT_THROW(geom->setInstanceTransforms(1U, vn::BufferSlice<float>::whole(storage)), std::out_of_range);
    EXPECT_THROW(geom->setInstanceCount(1U, 1U), std::out_of_range);
    EXPECT_THROW(geom->clearInstanceCount(1U), std::out_of_range);
    EXPECT_THROW(geom->clearInstanceTransforms(1U), std::out_of_range);
}

TEST(PrimitiveInstancingTest, CullingUsesTheInstancesOwnBounds)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  geom = geometryOf(*makeUnitTriangle());
    root->addChild(geom);

    sptr<vn::Buffer<float>> storage = identityInstances(1);
    {
        auto edit = storage->edit();
        edit[12]  = 4000.0f;
    }
    geom->setInstanceTransforms(0U, vn::BufferSlice<float>::whole(storage));

    // The geometry's data box is at the origin; the instance is at x=4000. The geometry's instance-aware
    // box must keep the draw when the camera is aimed at the placement, not cull it at the origin.
    Camera cam;
    cam.lookAt(Vec3d(4000.0, 0.0, 5.0), Vec3d(4000.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    cam.setPerspective(60.0, 0.1, 1000.0);
    cam.setAspect(kSceneAspect);

    const auto commands = scene.collectDrawItems(&cam);
    ASSERT_EQ(commands->size(), 1u);
    EXPECT_EQ((*commands)[0].instance_count, 1u);
}

TEST(PrimitiveInstancingTest, EachPrimitiveOwnsItsInstanceStream)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  geom = geometryOf(*makeUnitTriangle());
    root->addChild(geom);
    ASSERT_NE(geom->primitive(0), nullptr);
    geom->addPrimitive(*geom->primitive(0));
    ASSERT_EQ(geom->primitiveCount(), 2u);

    sptr<vn::Buffer<float>> first_stream  = identityInstances(2);
    sptr<vn::Buffer<float>> second_stream = identityInstances(3);
    geom->setInstanceTransforms(0u, vn::BufferSlice<float>::whole(first_stream));
    geom->setInstanceTransforms(1u, vn::BufferSlice<float>::whole(second_stream));
    geom->setInstanceCount(0u, 1u);

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = scene.collectDrawItems(&cam);
    ASSERT_EQ(commands->size(), 2u);
    EXPECT_EQ((*commands)[0].instance_count, 1u) << "primitive 0 draws its own visible prefix";
    EXPECT_EQ((*commands)[1].instance_count, 3u) << "primitive 1 keeps its own stream and count";
    EXPECT_EQ((*commands)[0].instance_transforms.values.get(), first_stream.get());
    EXPECT_EQ((*commands)[1].instance_transforms.values.get(), second_stream.get());
}

TEST(PrimitiveInstancingTest, ABufferEditReachesSceneBoundsAndPickingWithoutAnEditCall)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  geom = geometryOf(*makeUnitTriangle());
    root->addChild(geom);

    sptr<vn::Buffer<float>> storage = identityInstances(1);
    geom->setInstanceTransforms(0U, vn::BufferSlice<float>::whole(storage));
    const std::uint64_t revision_before = geom->revision();
    const std::uint64_t epoch_before    = geom->contentEpoch();

    {
        auto edit = storage->edit();
        edit[12]  = 4.0f; // instance translates to x = 4
    }

    // The buffer's own revision is the one announcement: no geometry setter is needed, and the geometry's shape
    // revision and content epoch do not move.
    EXPECT_EQ(geom->revision(), revision_before);
    EXPECT_EQ(geom->contentEpoch(), epoch_before);

    // Both the scene's box and scene picking read the live row table refreshed from the watched buffer revision.
    EXPECT_NEAR(scene.boundingBox().max().x, 5.0, 1e-6);
    const vn::geom::spatial::Rayd moved_ray(vn::math::Point3d(4.25, 0.25, 1.0), Vec3d(0, 0, -1));
    const RayIntersectionResult   moved = RayIntersection::intersectScene(moved_ray, &scene);
    ASSERT_TRUE(moved.hit);
    EXPECT_EQ(moved.geometry.get(), geom.get());
    EXPECT_EQ(moved.instanceIndex, 0u);
    const vn::geom::spatial::Rayd old_ray(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0, 0, -1));
    EXPECT_FALSE(RayIntersection::intersectScene(old_ray, &scene).hit);
}

TEST(PrimitiveInstancingTest, PickingReportsThePrimitiveAndTheInstanceThatWasHit)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  geom = geometryOf(*makeUnitTriangle());
    root->addChild(geom);

    sptr<vn::Buffer<float>> storage = identityInstances(2);
    {
        auto edit     = storage->edit();
        edit[16 + 12] = 2.0f;
    }
    geom->setInstanceTransforms(0U, vn::BufferSlice<float>::whole(storage));

    const vn::geom::spatial::Rayd ray(vn::math::Point3d(2.25, 0.25, 1.0), Vec3d(0, 0, -1));
    const RayIntersectionResult   result = RayIntersection::intersectScene(ray, &scene);
    ASSERT_TRUE(result.hit);
    EXPECT_EQ(result.geometry.get(), geom.get());
    EXPECT_EQ(result.primitiveIndex, 0u);
    EXPECT_EQ(result.instanceIndex, 1u);
    EXPECT_NEAR(result.point.x, 2.25, 1e-6);
    EXPECT_NEAR(result.point.y, 0.25, 1e-6);

    // Picking follows the instance count: the second instance is not there once the primitive hides it.
    geom->setInstanceCount(0U, 1u);
    EXPECT_FALSE(RayIntersection::intersectScene(ray, &scene).hit);
    EXPECT_TRUE(RayIntersection::intersectScene(vn::geom::spatial::Rayd(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0, 0, -1)), &scene).hit);
}

TEST(RayIntersectionTest, AllHitsCollectsEveryTriangleSortedByDepth)
{
    // One geometry with two front-facing triangles stacked along -Z: a ray
    // through their centres pierces both, so AllHits returns both hits sorted
    // near to far while Nearest returns only the closer one.
    auto scene = vn::make_shared<Scene>();
    auto node  = vn::make_shared<Group>();
    auto mesh  = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f),
                         vn::math::Vec3f(1.0f, 0.0f, 0.0f),
                         vn::math::Vec3f(0.0f, 1.0f, 0.0f),
                         vn::math::Vec3f(0.0f, 0.0f, -2.0f),
                         vn::math::Vec3f(1.0f, 0.0f, -2.0f),
                         vn::math::Vec3f(0.0f, 1.0f, -2.0f) });
    auto geom = geometryOf(*mesh);
    node->addChild(geom);
    scene->setRoot(node);

    vn::geom::spatial::Rayd ray(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0, 0, -1));

    // Default AllHits: every triangle hit, sorted by depth.
    const auto all = RayIntersection::intersectSceneAll(ray, scene.get());
    ASSERT_EQ(all.size(), 2u);
    EXPECT_NEAR(all[0].distance, 1.0, 1e-6);
    EXPECT_NEAR(all[0].point.z, 0.0, 1e-6);
    EXPECT_NEAR(all[1].distance, 3.0, 1e-6);
    EXPECT_NEAR(all[1].point.z, -2.0, 1e-6);
    EXPECT_EQ(all[0].geometry.get(), geom.get());
    EXPECT_EQ(all[1].geometry.get(), geom.get());

    // Nearest mode keeps only the closest hit per geometry.
    const auto nearest = RayIntersection::intersectSceneAll(ray, scene.get(), RayIntersection::Mode::Nearest);
    ASSERT_EQ(nearest.size(), 1u);
    EXPECT_NEAR(nearest[0].distance, 1.0, 1e-6);

    RayIntersectionResult single = RayIntersection::intersectScene(ray, scene.get());
    EXPECT_TRUE(single.hit);
    EXPECT_NEAR(single.distance, 1.0, 1e-6);
}

TEST(RayIntersectionTest, ASingularWorldTransformIsSkipped)
{
    // Matrix4x4::inverted() cannot report failure (it returns the original matrix for a singular
    // one), so the picker used to build its local space from a matrix that is not the inverse at
    // all and answered from that wrong space. A world transform that collapses an axis has no
    // volume to intersect, so the only honest answer is "miss".
    auto geom      = geometryOf(*makeUnitTriangle());
    auto root      = vn::make_shared<Group>();
    auto transform = vn::make_shared<MatrixTransform>();
    transform->setMatrix(vn::math::scale(Vec3d(0.0, 1.0, 1.0))); // x collapsed
    transform->addChild(geom);
    root->addChild(transform);
    auto scene = vn::make_shared<Scene>();
    scene->setRoot(root);

    // The ray crosses the triangle's plane exactly on the collapsed axis, i.e. the AABB slab test
    // alone cannot reject it — the invertibility check is what has to.
    vn::geom::spatial::Rayd ray(vn::math::Point3d(0.0, 0.25, 1.0), Vec3d(0, 0, -1));
    EXPECT_FALSE(RayIntersection::intersect(ray, geom, transform->matrix()).hit);
    EXPECT_FALSE(RayIntersection::intersectScene(ray, scene.get()).hit);

    // Positive control: the same setup with a real (tiny) scale still hits, so the guard rejects
    // degeneracy rather than "everything that is not the identity".
    auto thin = vn::make_shared<MatrixTransform>();
    thin->setMatrix(vn::math::scale(Vec3d(1e-4, 1.0, 1.0)));
    EXPECT_TRUE(RayIntersection::intersect(ray, geom, thin->matrix()).hit);
}

TEST(RayIntersectionTest, TheLayerMaskSelectsWhatIsPicked)
{
    // Picking is a second consumer of the layer declaration: the same selection the collection applies
    // (visible gate; the drawn node's resolved layers against the mask; a re-declaration counts).
    auto scene = vn::make_shared<Scene>();
    auto root  = vn::make_shared<Group>();

    auto near_geom = geometryOf(*makeUnitTriangle()); // hit at distance 1
    near_geom->setName(u8"near");
    auto far_place = vn::make_shared<MatrixTransform>();
    far_place->setMatrix(vn::math::translate(Vec3d(0.0, 0.0, -2.0)));
    auto far_geom = geometryOf(*makeUnitTriangle()); // hit at distance 3
    far_geom->setName(u8"far");
    far_geom->setLayers(1u << 2); // a "caster" in this test
    far_place->addChild(far_geom);

    root->addChild(near_geom);
    root->addChild(far_place);
    scene->setRoot(root);

    vn::geom::spatial::Rayd ray(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0, 0, -1));

    // Default: everything visible is picked - the near triangle wins the nearest query.
    EXPECT_EQ(RayIntersection::intersectScene(ray, scene.get()).geometry->name(), u8"near");
    EXPECT_EQ(RayIntersection::intersectSceneAll(ray, scene.get()).size(), 2u);

    // A mask without layer 2 leaves the far triangle out; a mask of only layer 2 keeps it.
    EXPECT_EQ(RayIntersection::intersectScene(ray, scene.get(), kDefaultLayer).geometry->name(), u8"near");
    EXPECT_EQ(RayIntersection::intersectScene(ray, scene.get(), 1u << 2).geometry->name(), u8"far");
    EXPECT_EQ(RayIntersection::intersectSceneAll(ray, scene.get(), RayIntersection::Mode::AllHits, kDefaultLayer).size(), 1u);

    // A re-declaration counts: the far triangle joins the default layer and is picked again.
    far_geom->setLayers(kDefaultLayer);
    EXPECT_EQ(RayIntersection::intersectSceneAll(ray, scene.get(), RayIntersection::Mode::AllHits, kDefaultLayer).size(), 2u);

    // The visibility gate still comes first: hiding the near triangle leaves the masked-out far one out.
    far_geom->setLayers(1u << 2);
    near_geom->setVisible(false);
    EXPECT_FALSE(RayIntersection::intersectScene(ray, scene.get(), kDefaultLayer).hit);
}

TEST(RayIntersectionTest, AFadedOutSubtreeIsNeitherDrawnNorPicked)
{
    // opacity is a fraction, clamped where it is authored, and ZERO means gone - no command and no hit.
    // Before this, a node at opacity 0 still produced a draw (blending nothing) and still answered a pick, so a part
    // faded all the way out still caught clicks; and two NEGATIVE multipliers down one fold came back out positive,
    // so the picture depended on how many nodes somebody had faded.
    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    auto node  = makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"tri");
    root->addChild(node);

    Camera cam;
    setupLookAtCamera(cam);
    vn::geom::spatial::Rayd ray(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0, 0, -1));
    ASSERT_TRUE(RayIntersection::intersectScene(ray, scene.get()).hit);
    ASSERT_EQ(scene->collectDrawItems(&cam)->size(), 1u);

    node->setOpacity(0.0F);
    EXPECT_FALSE(RayIntersection::intersectScene(ray, scene.get()).hit) << "a faded-out part is not a pick target";
    EXPECT_TRUE(scene->collectDrawItems(&cam)->empty()) << "and it is not a draw either";

    node->setOpacity(-1.0F);
    EXPECT_FLOAT_EQ(node->opacity(), 0.0F) << "the setter clamps, so the fold cannot come back through two negatives";
    scene->setOpacity(-2.0F);
    EXPECT_FLOAT_EQ(scene->opacity(), 0.0F) << "a negative multiplier is not a stronger statement";
    scene->setOpacity(2.0F);
    EXPECT_FLOAT_EQ(scene->opacity(), 1.0F);

    // The same query's other gate: a HIDDEN SCENE has no picture and therefore nothing to pick.
    node->setOpacity(1.0F);
    ASSERT_TRUE(RayIntersection::intersectScene(ray, scene.get()).hit);
    scene->setVisible(false);
    EXPECT_FALSE(RayIntersection::intersectScene(ray, scene.get()).hit) << "a hidden scene has nothing to pick";
    EXPECT_TRUE(scene->collectDrawItems(&cam)->empty());
}

TEST(RayIntersectionTest, ASceneWhoseRootMovedUnderAnotherTreeHasNoPictureToPick)
{
    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"tri"));
    const vn::geom::spatial::Rayd ray(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0.0, 0.0, -1.0));
    ASSERT_TRUE(RayIntersection::intersectScene(ray, scene.get()).hit);

    auto host = vn::make_shared<Group>();
    host->addChild(root);
    ASSERT_NE(root->parent(), nullptr) << "the node is no longer a root";
    EXPECT_FALSE(RayIntersection::intersectScene(ray, scene.get()).hit) << "a scene whose root is attached elsewhere has no picture";
    EXPECT_TRUE(RayIntersection::intersectSceneAll(ray, scene.get(), RayIntersection::Mode::AllHits).empty());

    // Re-stating the same node as the scene's root detaches it again, and the picture (and the pick) returns.
    scene->setRoot(root);
    EXPECT_EQ(root->parent(), nullptr);
    EXPECT_TRUE(RayIntersection::intersectScene(ray, scene.get()).hit) << "the same root re-attached is the root again";
}

// ============ Material ============

TEST(MaterialTest, Defaults)
{
    // The defaults are the ones the ABI block states (ShaderAbi.hpp): content with no material and content with a
    // default one look the same, so "the default material" has one definition rather than two.
    Material mat;
    const MaterialParameters& values = mat.resolved();
    EXPECT_FLOAT_EQ(values.base_color.r, 0.8f);
    EXPECT_FLOAT_EQ(values.base_color.a, 1.0f);
    EXPECT_FLOAT_EQ(values.emissive.r, 0.0f);
    EXPECT_FLOAT_EQ(values.emissive.a, 1.0f) << "the default strength is 1, on a colour that emits nothing";
    EXPECT_FLOAT_EQ(values.metallic, 0.0f);
    EXPECT_FLOAT_EQ(values.roughness, 0.5f) << "the geometry-side PbrMaterial states the same default";
    EXPECT_FLOAT_EQ(values.occlusion, 1.0f);
    EXPECT_EQ(values.alpha_mode, AlphaMode::Opaque);
    EXPECT_FLOAT_EQ(values.alpha_cutoff, 0.5f);
    EXPECT_EQ(values.textures[static_cast<std::size_t>(TextureSlot::BaseColor)].texture, nullptr);
    EXPECT_EQ(mat.revision(), 0u);
}

TEST(MaterialTest, Setters)
{
    Material mat;
    mat.setName(u8"red");
    mat.setBaseColor(Colorf(1.0f, 0.0f, 0.0f, 0.5f));
    mat.setEmissive(Colorf(0.2f, 0.1f, 0.0f, 2.0f));
    mat.setMetallic(0.75f);
    mat.setRoughness(0.25f);
    mat.setOcclusion(0.5f);
    mat.setNormalScale(0.4f);
    mat.setOcclusionStrength(0.7f);
    mat.setDoubleSided(true);
    mat.setAlphaMode(AlphaMode::Blend);
    mat.setAlphaCutoff(0.125f);

    EXPECT_EQ(mat.name(), u8"red");
    const MaterialParameters& values = mat.resolved();
    EXPECT_FLOAT_EQ(values.base_color.r, 1.0f);
    EXPECT_FLOAT_EQ(values.base_color.a, 0.5f);
    EXPECT_FLOAT_EQ(values.emissive.b, 0.0f);
    EXPECT_FLOAT_EQ(values.emissive.a, 2.0f) << "emissive alpha is the STRENGTH, not an opacity";
    EXPECT_FLOAT_EQ(values.metallic, 0.75f);
    EXPECT_FLOAT_EQ(values.roughness, 0.25f);
    EXPECT_FLOAT_EQ(values.occlusion, 0.5f);
    EXPECT_FLOAT_EQ(values.normal_scale, 0.4f);
    EXPECT_FLOAT_EQ(values.occlusion_strength, 0.7f);
    ASSERT_TRUE(values.double_sided.has_value());
    EXPECT_TRUE(*values.double_sided);
    EXPECT_EQ(values.alpha_mode, AlphaMode::Blend);
    EXPECT_FLOAT_EQ(values.alpha_cutoff, 0.125f);
}

TEST(MaterialTest, AMaterialsTwoSidedStatementReachesAuthoredCulling)
{
    auto material = vn::make_shared<Material>();
    material->setDoubleSided(false);
    DrawItem one_sided(sptr<Geometry>(), material, Mat4d{});
    ASSERT_TRUE(one_sided.authored_state.cullMode.has_value());
    EXPECT_EQ(*one_sided.authored_state.cullMode, CullMode::Back);

    material->setDoubleSided(true);
    DrawItem two_sided(sptr<Geometry>(), material, Mat4d{});
    ASSERT_TRUE(two_sided.authored_state.cullMode.has_value());
    EXPECT_EQ(*two_sided.authored_state.cullMode, CullMode::None);

    // An explicit StateNode cull statement wins over the material's statement.
    material->setDoubleSided(false);
    DrawItem explicit_cull(sptr<Geometry>(), material, Mat4d{});
    explicit_cull.authored_state.cullMode = CullMode::Front;
    explicit_cull.applyMaterialSides();
    ASSERT_TRUE(explicit_cull.authored_state.cullMode.has_value());
    EXPECT_EQ(*explicit_cull.authored_state.cullMode, CullMode::Front);

    material->clearDoubleSided();
    DrawItem unspecified(sptr<Geometry>(), material, Mat4d{});
    EXPECT_FALSE(unspecified.authored_state.cullMode.has_value()) << "unstated leaves the engine default (no culling)";
}

TEST(MaterialTest, CarriesTheFiveTextureSlots)
{
    auto texture = vn::make_shared<Texture2D>(4, 4, PixelFormat::Rgba8Srgb);
    auto other   = vn::make_shared<Texture2D>(2, 2, PixelFormat::Rgba8Unorm);

    Material mat;
    for (const TextureSlot slot :
         { TextureSlot::BaseColor, TextureSlot::MetallicRoughness, TextureSlot::Normal, TextureSlot::Occlusion, TextureSlot::Emissive })
    {
        EXPECT_EQ(mat.resolved().textures[static_cast<std::size_t>(slot)].texture, nullptr);
        EXPECT_EQ(mat.resolved().textures[static_cast<std::size_t>(slot)].texture, nullptr);
    }
    EXPECT_EQ(mat.resolved().textures[static_cast<std::size_t>(TextureSlot::BaseColor)].sampler, Sampler{})
        << "an absent slot still states the default read state";

    Sampler state;
    state.address_u = Sampler::AddressMode::ClampToEdge;
    mat.setTexture(TextureSlot::BaseColor, texture, state);
    mat.setTexture(TextureSlot::MetallicRoughness, other);

    EXPECT_EQ(mat.resolved().textures[static_cast<std::size_t>(TextureSlot::BaseColor)].texture, texture.get());
    EXPECT_EQ(mat.resolved().textures[static_cast<std::size_t>(TextureSlot::MetallicRoughness)].texture, other.get());
    EXPECT_EQ(mat.resolved().textures[static_cast<std::size_t>(TextureSlot::Normal)].texture, nullptr);
    EXPECT_NE(mat.resolved().textures[static_cast<std::size_t>(TextureSlot::BaseColor)].texture, nullptr);
    EXPECT_EQ(mat.resolved().textures[static_cast<std::size_t>(TextureSlot::BaseColor)].sampler.address_u,
              Sampler::AddressMode::ClampToEdge)
        << "the slot carries its own read state, not the cache's default";
    EXPECT_EQ(texture.useCount(), 2u);

    mat.clearTexture(TextureSlot::BaseColor);
    EXPECT_EQ(mat.resolved().textures[static_cast<std::size_t>(TextureSlot::BaseColor)].texture, nullptr);
    EXPECT_EQ(mat.resolved().textures[static_cast<std::size_t>(TextureSlot::BaseColor)].texture, nullptr);
    EXPECT_EQ(texture.useCount(), 1u) << "clearing the slot released the material's reference";
}

/**
 * @brief The material counts its own shading edits, and only those.
 *
 * Every content type a backend answers for carries a revision, and a material is the one that can move its own: each
 * of its shading values travels through a setter, so the setter reports the change and no consumer has to read the
 * values back to find out. Two properties make that safe rather than noisy - re-applying the value a material already
 * holds is not a change (a host that recomputes its settings every frame writes nothing), and the NAME is not shading
 * (renaming a material cannot make anything rebuild).
 */
TEST(MaterialTest, TheRevisionMovesWhenAShadingValueChanges)
{
    auto     texture = vn::make_shared<Texture2D>(4, 4, PixelFormat::Rgba8Srgb);
    Material mat;
    EXPECT_EQ(mat.revision(), 0u) << "a material nobody changed has not changed";

    mat.setBaseColor(Colorf(1.0f, 0.0f, 0.0f, 1.0f));
    EXPECT_EQ(mat.revision(), 1u);
    mat.setEmissive(Colorf(0.0f, 0.0f, 1.0f, 1.0f));
    mat.setMetallic(0.5f);
    mat.setRoughness(0.1f);
    mat.setOcclusion(0.75f);
    mat.setAlphaMode(AlphaMode::Mask);
    mat.setAlphaCutoff(0.25f);
    mat.setTexture(TextureSlot::BaseColor, texture);
    EXPECT_EQ(mat.revision(), 8u) << "every shading value that moved is one edit";

    // Same values again: nothing changed, so nothing moves. This is what keeps a host that re-applies its settings
    // every frame from rebuilding every material row every frame.
    mat.setBaseColor(Colorf(1.0f, 0.0f, 0.0f, 1.0f));
    mat.setEmissive(Colorf(0.0f, 0.0f, 1.0f, 1.0f));
    mat.setMetallic(0.5f);
    mat.setRoughness(0.1f);
    mat.setOcclusion(0.75f);
    mat.setAlphaMode(AlphaMode::Mask);
    mat.setAlphaCutoff(0.25f);
    mat.setTexture(TextureSlot::BaseColor, texture);
    EXPECT_EQ(mat.revision(), 8u) << "re-applying what the material already holds is not an edit";

    // A name is a label, not shading.
    mat.setName(u8"red");
    EXPECT_EQ(mat.revision(), 8u) << "renaming a material is not a shading change";

    // Clearing the texture is a change (the picture loses its map).
    mat.clearTexture(TextureSlot::BaseColor);
    EXPECT_EQ(mat.revision(), 9u);
}

// ============ Material inheritance ============

namespace
{

/**
 * @brief Collects the commands of a scene rooted at @p root.
 */
std::vector<DrawItem> commandsOf(const sptr<Node>& root, Camera& camera)
{
    Scene scene;
    scene.setRoot(root);
    return (*scene.collectDrawItems(&camera));
}

} // namespace

TEST(MaterialInheritanceTest, ASubtreeMaterialCoversEveryGeometryUnderIt)
{
    // The point of the feature: one material on a subtree instead of one per Geometry.
    auto material = vn::make_shared<Material>();
    auto state    = vn::make_shared<StateNode>();
    state->setMaterial(material);
    state->addChild(geometryOf(*makeUnitTriangle()));

    Camera camera;
    setupLookAtCamera(camera);
    const auto commands = commandsOf(state, camera);

    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), material.get());
}

TEST(MaterialInheritanceTest, AGeometrysOwnMaterialWinsOverAnAncestor)
{
    auto inherited = vn::make_shared<Material>();
    auto own       = vn::make_shared<Material>();

    auto geometry = geometryOf(*makeUnitTriangle());
    geometry->setMaterial(own);

    auto state = vn::make_shared<StateNode>();
    state->setMaterial(inherited);
    state->addChild(geometry);

    Camera camera;
    setupLookAtCamera(camera);
    const auto commands = commandsOf(state, camera);

    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), own.get()) << "the leaf is consulted first";
}

TEST(MaterialInheritanceTest, TheNearestAncestorWinsWhenSeveralSetOne)
{
    auto outermost = vn::make_shared<Material>();
    auto innermost = vn::make_shared<Material>();

    auto inner = vn::make_shared<StateNode>();
    inner->setMaterial(innermost);
    inner->addChild(geometryOf(*makeUnitTriangle()));

    auto outer = vn::make_shared<StateNode>();
    outer->setMaterial(outermost);
    outer->addChild(inner);

    Camera camera;
    setupLookAtCamera(camera);
    const auto commands = commandsOf(outer, camera);

    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), innermost.get()) << "a material replaces the shading wholesale";
}

TEST(MaterialInheritanceTest, ClearingTheOverrideRestoresInheritance)
{
    auto inherited = vn::make_shared<Material>();

    auto inner = vn::make_shared<StateNode>();
    inner->setMaterial(vn::make_shared<Material>());
    inner->addChild(geometryOf(*makeUnitTriangle()));

    auto outer = vn::make_shared<StateNode>();
    outer->setMaterial(inherited);
    outer->addChild(inner);

    Camera camera;
    setupLookAtCamera(camera);

    inner->clearMaterial();
    const auto commands = commandsOf(outer, camera);

    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), inherited.get());
}

TEST(MaterialInheritanceTest, TwoSubtreesWithDifferentMaterialsResolveSeparately)
{
    // Resolution is per PATH, not a single "first one found": two branches of one tree keep their own.
    auto left_material  = vn::make_shared<Material>();
    auto right_material = vn::make_shared<Material>();

    auto left = vn::make_shared<StateNode>();
    left->setMaterial(left_material);
    left->addChild(geometryOf(*makeUnitTriangle()));

    auto right = vn::make_shared<StateNode>();
    right->setMaterial(right_material);
    right->addChild(geometryOf(*makeUnitTriangle()));

    auto root = vn::make_shared<Group>();
    root->addChild(left);
    root->addChild(right);

    Camera camera;
    setupLookAtCamera(camera);
    const auto commands = commandsOf(root, camera);

    ASSERT_EQ(commands.size(), 2u);
    EXPECT_EQ(commands[0].material.asset().get(), left_material.get());
    EXPECT_EQ(commands[1].material.asset().get(), right_material.get());
}

TEST(MaterialInheritanceTest, WithoutAnyMaterialTheCommandCarriesNone)
{
    // Null has to stay reachable: that is how "let the engine default apply" is expressed.
    auto state = vn::make_shared<StateNode>();
    state->addChild(geometryOf(*makeUnitTriangle()));

    Camera camera;
    setupLookAtCamera(camera);
    const auto commands = commandsOf(state, camera);

    ASSERT_EQ(commands.size(), 1u);
    EXPECT_TRUE(commands[0].material.empty());
}

// ============ Texture ============

TEST(TextureTest, A2DTextureIsOneFace)
{
    Texture2D texture(8, 4, PixelFormat::Rgba8Unorm, 2);

    EXPECT_EQ(texture.kind(), Texture::Kind::D2);
    EXPECT_EQ(texture.layerCount(), 1);
    EXPECT_EQ(texture.width(), 8);
    EXPECT_EQ(texture.height(), 4);
    EXPECT_EQ(texture.format(), PixelFormat::Rgba8Unorm);
    EXPECT_EQ(texture.mipCount(), 2);
    EXPECT_EQ(texture.layer(0), nullptr);
    EXPECT_FALSE(texture.isComplete());
}

TEST(TextureTest, ACubeTextureIsSixFacesSharingOneDescription)
{
    CubeMap texture(16, PixelFormat::Rgba8Unorm);

    EXPECT_EQ(texture.layerCount(), 6);
    EXPECT_EQ(texture.width(), 16);
    EXPECT_EQ(texture.height(), 16);

    for (int face = 0; face < 6; ++face) {
        EXPECT_FALSE(texture.hasLayer(face)) << "face " << face;
    }
}

TEST(TextureTest, BecomesCompleteOnlyWhenEveryFaceIsFilled)
{
    CubeMap texture(4, PixelFormat::Rgba8Unorm);

    for (int face = 0; face < 5; ++face) {
        texture.setLayer(face, sourceImage(texture, 1));
        EXPECT_FALSE(texture.isComplete()) << "face " << face;
    }

    texture.setLayer(5, sourceImage(texture, 1));
    EXPECT_TRUE(texture.isComplete());
}

TEST(TextureTest, HoldsItsFacesByStrongReference)
{
    CubeMap texture(4, PixelFormat::Rgba8Unorm);

    sptr<const Image> face = sourceImage(texture, 1);
    texture.setLayer(2, face);

    EXPECT_EQ(texture.layer(2), face.get());
    EXPECT_EQ(face.useCount(), 2u);

    texture.setLayer(2, nullptr);
    EXPECT_EQ(face.useCount(), 1u);
    EXPECT_FALSE(texture.hasLayer(2));
}

TEST(TextureTest, AnOutOfRangeFaceIsRejectedWhenWritten)
{
    Texture2D d2(4, 4, PixelFormat::Rgba8Unorm);
    CubeMap   cube(4, PixelFormat::Rgba8Unorm);

    EXPECT_THROW(d2.setLayer(1, nullptr), std::out_of_range);
    EXPECT_THROW(d2.setLayer(-1, nullptr), std::out_of_range);
    EXPECT_THROW(cube.setLayer(6, nullptr), std::out_of_range);

    // Reading outside the shape is a query, not a mistake: it answers "no such face".
    EXPECT_EQ(d2.layer(1), nullptr);
    EXPECT_EQ(cube.layer(-1), nullptr);
    EXPECT_FALSE(d2.hasLayer(1));
}

TEST(TextureTest, RejectsASourceThatDoesNotMatchTheDescription)
{
    Texture2D texture(8, 4, PixelFormat::Rgba8Unorm, 2);

    // Each of these differs from the description in exactly one field, so the check that fires is the one
    // under test rather than an earlier one.
    sptr<const Image> wrong_format = vn::make_shared<Image>(8, 4, PixelFormat::Rgba32Float, 2);
    sptr<const Image> wrong_size = vn::make_shared<Image>(4, 4, PixelFormat::Rgba8Unorm, 2);
    sptr<const Image> wrong_mips = vn::make_shared<Image>(8, 4, PixelFormat::Rgba8Unorm, 1);

    EXPECT_THROW(texture.setLayer(0, wrong_format), std::invalid_argument);
    EXPECT_THROW(texture.setLayer(0, wrong_size), std::invalid_argument);
    EXPECT_THROW(texture.setLayer(0, wrong_mips), std::invalid_argument);
    EXPECT_FALSE(texture.hasLayer(0)) << "a rejected source must not be stored";

    texture.setLayer(0, sourceImage(texture, 2));
    EXPECT_TRUE(texture.hasLayer(0));
    EXPECT_TRUE(texture.isComplete());
}

TEST(TextureTest, RejectsAnImpossibleDescription)
{
    EXPECT_THROW(Texture2D(0, 4, PixelFormat::Rgba8Unorm), std::invalid_argument);
    EXPECT_THROW(Texture2D(4, 0, PixelFormat::Rgba8Unorm), std::invalid_argument);
    EXPECT_THROW(CubeMap(4, PixelFormat::Unknown), std::invalid_argument);

    // 4x4 holds exactly 3 levels, so 0 and 4 are both impossible.
    EXPECT_THROW(CubeMap(4, PixelFormat::Rgba8Unorm, 0), std::invalid_argument);
    EXPECT_THROW(CubeMap(4, PixelFormat::Rgba8Unorm, 4), std::invalid_argument);

    EXPECT_NO_THROW(CubeMap(4, PixelFormat::Rgba8Unorm, 3));
}

TEST(TextureTest, KindNamesItselfForDiagnostics)
{
    EXPECT_STREQ(Texture::kindName(Texture::Kind::D2), "D2");
    EXPECT_STREQ(Texture::kindName(Texture::Kind::Cube), "Cube");
    EXPECT_STREQ(Texture::kindName(static_cast<Texture::Kind>(99)), "Unknown");
}

TEST(TextureTest, FillingAFaceBumpsTheContentRevision)
{
    // A backend caches the uploaded image per texture ADDRESS, so a re-filled texture has to be
    // distinguishable from an unchanged one or it keeps sampling the old upload — the same failure the
    // shader program's revision exists to prevent.
    Texture2D texture(4, 4, PixelFormat::Rgba8Unorm);
    EXPECT_EQ(texture.revision(), 0u);

    texture.setLayer(0, sourceImage(texture, 1));
    const std::uint64_t after_fill = texture.revision();
    EXPECT_GT(after_fill, 0u);

    // Reading is not a mutation.
    (void)texture.layer(0);
    (void)texture.isComplete();
    EXPECT_EQ(texture.revision(), after_fill);

    // Replacing the pixels counts, as does clearing the face.
    texture.setLayer(0, sourceImage(texture, 1));
    EXPECT_GT(texture.revision(), after_fill);

    const std::uint64_t before_clear = texture.revision();
    texture.setLayer(0, nullptr);
    EXPECT_GT(texture.revision(), before_clear);
}

// ============ Texture2D / CubeMap ============

TEST(Texture2DTest, IsOneImageAndTakesNoFaceIndex)
{
    Texture2D texture(8, 4, PixelFormat::Rgba8Unorm, 2);

    EXPECT_EQ(texture.kind(), Texture::Kind::D2);
    EXPECT_EQ(texture.layerCount(), 1);
    EXPECT_EQ(texture.layerCount(), 1);
    EXPECT_EQ(texture.width(), 8);
    EXPECT_EQ(texture.height(), 4);
    EXPECT_EQ(texture.image(), nullptr);
    EXPECT_FALSE(texture.isComplete());

    texture.setImage(sourceImage(texture, 2));
    EXPECT_TRUE(texture.isComplete());
    EXPECT_EQ(texture.image(), texture.layer(0));
    EXPECT_EQ(texture.layer(0), texture.image());
}

TEST(Texture2DTest, AnOutOfRangeLayerIsAbsent)
{
    Texture2D texture(4, 4, PixelFormat::Rgba8Unorm);

    // The shape-agnostic spelling follows the same rule as the numbered one: reading outside the shape is a
    // query with the answer "no such layer", not an error.
    EXPECT_EQ(texture.layer(1), nullptr);
    EXPECT_EQ(texture.layer(-1), nullptr);
}

TEST(Texture2DTest, RejectsAnImageThatDoesNotMatchTheDescription)
{
    Texture2D texture(8, 4, PixelFormat::Rgba8Unorm, 2);

    sptr<const Image> wrong_size = vn::make_shared<Image>(4, 4, PixelFormat::Rgba8Unorm, 2);
    EXPECT_THROW(texture.setImage(wrong_size), std::invalid_argument);
    EXPECT_EQ(texture.image(), nullptr) << "a rejected image must not be stored";

    texture.setImage(sourceImage(texture, 2));
    EXPECT_EQ(texture.image()->width(), 8);
}

TEST(CubeMapTest, IsSixSquareFacesOfOneSize)
{
    // The faces are square BY CONSTRUCTION: a cube whose faces were not square is a description no sampling
    // hardware accepts, so the size is stated once and cannot disagree with itself.
    CubeMap cube(16, PixelFormat::Rgba8Unorm, 3);

    EXPECT_EQ(cube.kind(), Texture::Kind::Cube);
    EXPECT_EQ(cube.layerCount(), 6);
    EXPECT_EQ(cube.width(), 16);
    EXPECT_EQ(cube.height(), 16);
    EXPECT_EQ(cube.mipCount(), 3);
    EXPECT_FALSE(cube.isComplete());
}

TEST(CubeMapTest, FacesAreNamedInTheLayerOrderVulkanReads)
{
    // The numbering is not a free choice: Vulkan fixes the layer order, so a named face has to land on the
    // layer a sampler will read it from — otherwise the cube samples the wrong sides and nothing else in the
    // pipeline would notice.
    EXPECT_EQ(static_cast<int>(CubeMap::Face::PosX), 0);
    EXPECT_EQ(static_cast<int>(CubeMap::Face::NegX), 1);
    EXPECT_EQ(static_cast<int>(CubeMap::Face::PosY), 2);
    EXPECT_EQ(static_cast<int>(CubeMap::Face::NegY), 3);
    EXPECT_EQ(static_cast<int>(CubeMap::Face::PosZ), 4);
    EXPECT_EQ(static_cast<int>(CubeMap::Face::NegZ), 5);

    EXPECT_STREQ(CubeMap::faceName(CubeMap::Face::PosX), "+X");
    EXPECT_STREQ(CubeMap::faceName(CubeMap::Face::NegZ), "-Z");
    EXPECT_STREQ(CubeMap::faceName(static_cast<CubeMap::Face>(99)), "Unknown");
}

TEST(CubeMapTest, EachFaceIsFilledAndReadBackByName)
{
    CubeMap cube(4, PixelFormat::Rgba8Unorm);

    sptr<const Image> front = sourceImage(cube, 1);
    cube.setFaceImage(CubeMap::Face::PosZ, front);

    EXPECT_EQ(cube.faceImage(CubeMap::Face::PosZ), front.get());
    EXPECT_EQ(cube.faceImage(CubeMap::Face::NegZ), nullptr);
    EXPECT_EQ(cube.layer(4), front.get()) << "faceImage(PosZ) must be the layer Vulkan reads as +Z";
    EXPECT_FALSE(cube.isComplete());

    for (const CubeMap::Face face : { CubeMap::Face::PosX, CubeMap::Face::NegX, CubeMap::Face::PosY, CubeMap::Face::NegY, CubeMap::Face::NegZ }) {
        cube.setFaceImage(face, sourceImage(cube, 1));
    }
    EXPECT_TRUE(cube.isComplete());
}

TEST(CubeMapTest, FillingAFaceBumpsTheContentRevision)
{
    CubeMap             cube(4, PixelFormat::Rgba8Unorm);
    const std::uint64_t before = cube.revision();

    cube.setFaceImage(CubeMap::Face::NegY, sourceImage(cube, 1));
    EXPECT_GT(cube.revision(), before);
}

TEST(TextureLayersTest, OneNumberedSpellingWalksAnyKind)
{
    // A consumer that does not care WHICH kind it holds walks `0..layerCount()-1` through `layer()` and is done -
    // that is the whole point of the layer vocabulary, so there is exactly ONE numbered spelling of a texture's
    // images (the cube's named faces are sugar over it, not a second view).
    Texture2D d2(4, 4, PixelFormat::Rgba8Unorm);
    d2.setImage(sourceImage(d2, 1));

    CubeMap cube(4, PixelFormat::Rgba8Unorm);
    for (int layer = 0; layer < 6; ++layer) {
        cube.setLayer(layer, sourceImage(cube, 1));
    }

    const Texture* shapes[2] = { &d2, &cube };
    for (const Texture* texture : shapes) {
        for (int index = 0; index < texture->layerCount(); ++index) {
            EXPECT_NE(texture->layer(index), nullptr) << Texture::kindName(texture->kind()) << " layer " << index;
            EXPECT_TRUE(texture->hasLayer(index)) << Texture::kindName(texture->kind()) << " layer " << index;
        }
        // An index outside the kind is a query, not a mistake: it answers "no such layer".
        EXPECT_EQ(texture->layer(texture->layerCount()), nullptr);
        EXPECT_FALSE(texture->hasLayer(texture->layerCount()));
    }

    EXPECT_EQ(d2.layerCount(), 1);
    EXPECT_EQ(cube.layerCount(), 6);
    // The cube's named face addresses the same slot as its layer index (Face order), which is what makes the
    // sugar safe rather than a second vocabulary.
    EXPECT_EQ(cube.faceImage(CubeMap::Face::NegY), cube.layer(static_cast<int>(CubeMap::Face::NegY)));
}

// ============ Geometry ============

TEST(GeometryTest, MeshCounts)
{
    auto geom = geometryOf(*makeUnitTriangle());

    EXPECT_EQ(geom->vertexCount(), 3u);
}

TEST(GeometryTest, NoShapeYieldsZero)
{
    auto geom = vn::make_shared<Geometry>();
    EXPECT_EQ(geom->vertexCount(), 0u);
    EXPECT_FALSE(geom->hasPositions());
    EXPECT_FALSE(geom->hasNormals());
    EXPECT_EQ(geom->primitiveCount(), 0u);
    EXPECT_TRUE(geom->boundingBox().isEmpty());
}

// ============ Node ============

TEST(NodeTest, LeafGeometryBinding)
{
    Group node;
    auto  geom = vn::make_shared<Geometry>();
    node.addChild(geom);
    EXPECT_EQ(node.children().size(), 1u);
    EXPECT_EQ(node.children()[0].get(), geom.get());
    node.removeChild(geom.get());
    EXPECT_EQ(node.children().size(), 0u);
}

TEST(NodeTest, MultipleLeafGeometries)
{
    Group node;
    auto  geom1 = vn::make_shared<Geometry>();
    auto  geom2 = vn::make_shared<Geometry>();
    node.addChild(geom1);
    node.addChild(geom2);

    EXPECT_EQ(node.children().size(), 2u);
    EXPECT_EQ(node.children()[0].get(), geom1.get());
    EXPECT_EQ(node.children()[1].get(), geom2.get());
}

TEST(NodeTest, ChildHierarchy)
{
    auto parent = vn::make_shared<Group>();
    auto child  = vn::make_shared<Node>();
    parent->addChild(child);

    EXPECT_EQ(parent->children().size(), 1u);
    EXPECT_EQ(child->parent(), parent.get());

    parent->removeChild(child.get());
    EXPECT_EQ(parent->children().size(), 0u);
    EXPECT_EQ(child->parent(), nullptr);
}

TEST(NodeTest, DestroyingParentDetachesSurvivingChild)
{
    auto child = vn::make_shared<Node>();
    {
        auto parent = vn::make_shared<MatrixTransform>();
        parent->setMatrix(vn::math::translate(Vec3d(3, 0, 0)));
        parent->addChild(child);

        ASSERT_EQ(child->parent(), parent.get());
        const Point3d world_origin = child->worldMatrix() * Point3d(0, 0, 0);
        EXPECT_NEAR(world_origin.x, 3.0, 1e-9);
    }

    EXPECT_EQ(child->parent(), nullptr);
    const Point3d world_origin = child->worldMatrix() * Point3d(0, 0, 0);
    EXPECT_NEAR(world_origin.x, 0.0, 1e-9);
    EXPECT_NEAR(world_origin.y, 0.0, 1e-9);
    EXPECT_NEAR(world_origin.z, 0.0, 1e-9);
}

TEST(NodeTest, ChildHierarchyReparentsInsteadOfAdoptingTwice)
{
    auto first  = vn::make_shared<Group>();
    auto second = vn::make_shared<Group>();
    auto child  = vn::make_shared<Node>();

    first->addChild(child);
    second->addChild(child);

    // The child moved: a node has exactly one parent, which is the invariant
    // the per-traversal world matrix / bounds cache relies on.
    EXPECT_EQ(first->children().size(), 0u);
    EXPECT_EQ(second->children().size(), 1u);
    EXPECT_EQ(child->parent(), second.get());
}

TEST(NodeTest, AddChildRejectsCycles)
{
    // A cyclic graph would make every tree traversal (command collection,
    // bounds, picking, find) recurse forever, so the add must be rejected and
    // leave the graph untouched.
    auto outer  = vn::make_shared<Group>();
    auto middle = vn::make_shared<Group>();
    auto leaf   = vn::make_shared<Group>();
    outer->addChild(middle);
    middle->addChild(leaf);

    // Self-parenting is rejected.
    outer->addChild(outer);
    EXPECT_EQ(outer->parent(), nullptr);
    EXPECT_EQ(outer->children().size(), 1u);

    // Direct cycle: making an ancestor a child of its own descendant.
    leaf->addChild(outer);
    EXPECT_EQ(leaf->children().size(), 0u);
    EXPECT_EQ(outer->parent(), nullptr);
    EXPECT_EQ(outer->children().size(), 1u);

    // Indirect cycle, one level up: middle adopting outer.
    middle->addChild(outer);
    EXPECT_EQ(middle->children().size(), 1u); // still just `leaf`
    EXPECT_EQ(middle->children()[0].get(), leaf.get());
    EXPECT_EQ(outer->children()[0].get(), middle.get());

    // The tree is still traversable (no infinite recursion) and its structure
    // is exactly the one built before the rejected adds.
    Scene scene;
    scene.setRoot(outer);
    auto geom = geometryOf(*makeUnitTriangle());
    leaf->addChild(geom);
    Camera cam;
    setupLookAtCamera(cam);
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
}

TEST(NodeTest, WorldTransformCascades)
{
    auto parent = vn::make_shared<MatrixTransform>();
    auto child  = vn::make_shared<MatrixTransform>();
    parent->addChild(child);

    // Parent translates by (1, 0, 0), child by (2, 0, 0).
    parent->setMatrix(vn::math::translate(Vec3d(1, 0, 0)));
    child->setMatrix(vn::math::translate(Vec3d(2, 0, 0)));

    // Child world origin = parent translation * child translation = (3, 0, 0).
    const auto origin = child->worldMatrix() * vn::math::Point3d(0, 0, 0);
    EXPECT_NEAR(origin.x, 3.0, 1e-9);
    EXPECT_NEAR(origin.y, 0.0, 1e-9);
    EXPECT_NEAR(origin.z, 0.0, 1e-9);
}

TEST(NodeTest, BoundingBoxWithTransform)
{
    auto node = vn::make_shared<MatrixTransform>();
    auto geom = geometryOf(*makeUnitTriangle());
    node->addChild(geom);
    node->setMatrix(vn::math::translate(Vec3d(10, 0, 0)));

    Aabbd box = node->boundingBox();
    // Local box [0,1]x[0,1] translated by +10 on X.
    EXPECT_NEAR(box.min().x, 10.0, 1e-9);
    EXPECT_NEAR(box.max().x, 11.0, 1e-9);
    EXPECT_NEAR(box.max().y, 1.0, 1e-9);
}

// ============ MatrixTransform / Group ============

TEST(MatrixTransformTest, MatrixRoundTrip)
{
    MatrixTransform mt;
    // Default matrix is identity.
    EXPECT_TRUE(mt.matrix().isIdentity());

    const Mat4d m = vn::math::translate(Vec3d(1, 2, 3));
    mt.setMatrix(m);
    EXPECT_NEAR(mt.matrix().element(0, 3), 1.0, 1e-9);
    EXPECT_NEAR(mt.matrix().element(1, 3), 2.0, 1e-9);
    EXPECT_NEAR(mt.matrix().element(2, 3), 3.0, 1e-9);
}

TEST(MatrixTransformTest, WorldMatrixAccumulatesNested)
{
    auto outer = vn::make_shared<MatrixTransform>();
    outer->setMatrix(vn::math::translate(Vec3d(1, 0, 0)));
    auto inner = vn::make_shared<MatrixTransform>();
    inner->setMatrix(vn::math::translate(Vec3d(0, 2, 0)));
    outer->addChild(inner);

    // Outer translation then inner translation: (1, 2, 0).
    const auto p = inner->worldMatrix() * vn::math::Point3d(0, 0, 0);
    EXPECT_NEAR(p.x, 1.0, 1e-9);
    EXPECT_NEAR(p.y, 2.0, 1e-9);
    EXPECT_NEAR(p.z, 0.0, 1e-9);
}

TEST(MatrixTransformTest, PlainGroupPassesTransformThrough)
{
    auto root = vn::make_shared<MatrixTransform>();
    root->setMatrix(vn::math::translate(Vec3d(1, 0, 0)));
    auto group = vn::make_shared<Group>();
    auto leaf  = vn::make_shared<MatrixTransform>();
    leaf->setMatrix(vn::math::translate(Vec3d(0, 0, 3)));
    root->addChild(group);
    group->addChild(leaf);

    // A plain Group contributes no matrix of its own.
    const auto p = leaf->worldMatrix() * vn::math::Point3d(0, 0, 0);
    EXPECT_NEAR(p.x, 1.0, 1e-9);
    EXPECT_NEAR(p.y, 0.0, 1e-9);
    EXPECT_NEAR(p.z, 3.0, 1e-9);
}

TEST(MatrixTransformTest, NestedBoundingBoxIsWorld)
{
    auto outer = vn::make_shared<MatrixTransform>();
    outer->setMatrix(vn::math::translate(Vec3d(10, 0, 0)));
    auto inner = vn::make_shared<MatrixTransform>();
    inner->setMatrix(vn::math::translate(Vec3d(0, 5, 0)));
    outer->addChild(inner);

    auto geom = geometryOf(*makeUnitTriangle());
    inner->addChild(geom);

    // World box: unit triangle [0,1]^2 placed by both translations.
    const Aabbd box = outer->boundingBox();
    EXPECT_NEAR(box.min().x, 10.0, 1e-9);
    EXPECT_NEAR(box.max().x, 11.0, 1e-9);
    EXPECT_NEAR(box.min().y, 5.0, 1e-9);
    EXPECT_NEAR(box.max().y, 6.0, 1e-9);
    EXPECT_NEAR(box.min().z, 0.0, 1e-9);
    EXPECT_NEAR(box.max().z, 0.0, 1e-9);
}

TEST(NodeTest, TheLocalBoxPlacedByTheWorldMatrixIsTheWorldBox)
{
    // ONE RULE, TWO SPELLINGS. The collection walk transforms each leaf's LOCAL box by the matrix IT
    // accumulated (see Scene.cpp's bounds cache); the leaf's own boundingBox() transforms the same local
    // box by its own worldMatrix(). On a chain with rotation, translation and non-uniform scale the two
    // must be the SAME box - if they could disagree, culling would decide differently depending on which
    // spelling asked.
    auto outer = vn::make_shared<MatrixTransform>();
    outer->setMatrix(vn::math::translate(Vec3d(3.0, -2.0, 1.0)) * vn::math::rotate(Vec3d(0.0, 0.0, 1.0), 0.7) * vn::math::scale(Vec3d(2.0, 0.5, 1.5)));
    auto inner = vn::make_shared<MatrixTransform>();
    inner->setMatrix(vn::math::rotate(Vec3d(1.0, 0.0, 0.0), 0.4) * vn::math::translate(Vec3d(0.0, 1.0, 0.0)));
    auto geom = geometryOf(*makeUnitTriangle());
    outer->addChild(inner);
    inner->addChild(geom);

    const Aabbd local = geom->localBounds();
    EXPECT_TRUE(local.isValid()) << "a triangle with positions has a local box";

    const Aabbd via_leaf = geom->boundingBox();
    const Aabbd via_walk = geom->localBounds().transformed(geom->worldMatrix());
    EXPECT_TRUE(via_leaf == via_walk) << "the walk's spelling and the leaf's spelling must be one box";

    // The local box belongs to the DATA, not to the placement: moving the chain leaves it alone while
    // the world box follows.
    const Aabbd local_before = geom->localBounds();
    outer->setMatrix(vn::math::translate(Vec3d(-5.0, 4.0, 2.0)));
    EXPECT_TRUE(geom->localBounds() == local_before) << "placement is not data";
    EXPECT_FALSE(geom->boundingBox() == via_leaf) << "while the world box follows the placement";
}

TEST(MatrixTransformTest, WorldMatrixIsOwnMatrixForSingleNode)
{
    // A lone MatrixTransform's worldMatrix is exactly its own matrix (no
    // self-doubling when folding the parent chain).
    auto node = vn::make_shared<MatrixTransform>();
    node->setMatrix(vn::math::translate(Vec3d(4, 0, 0)));
    const auto p = node->worldMatrix() * vn::math::Point3d(0, 0, 0);
    EXPECT_NEAR(p.x, 4.0, 1e-9);
}

// ============ PositionAttitudeTransform ============

TEST(PositionAttitudeTransformTest, ComposesPositionAttitudeScaleAndPivot)
{
    PositionAttitudeTransform node;
    EXPECT_TRUE(node.matrix().isIdentity());
    EXPECT_EQ(node.position(), Point3d(0, 0, 0));
    EXPECT_EQ(node.attitude(), Quatd());
    EXPECT_EQ(node.scale(), Vec3d(1, 1, 1));
    EXPECT_EQ(node.pivot(), Point3d(0, 0, 0));

    node.setPosition(Point3d(1, 2, 3));
    node.setAttitude(Quatd(vn::math::PI_HALF, Vec3d(0, 0, 1)));
    node.setScale(Vec3d(2, 3, 4));

    // T * R * S on (1, 0, 0): scale -> (2, 0, 0), quarter turn about Z -> (0, 2, 0), translate -> (1, 4, 3).
    const auto p = node.matrix() * Point3d(1, 0, 0);
    EXPECT_NEAR(p.x, 1.0, 1e-9);
    EXPECT_NEAR(p.y, 4.0, 1e-9);
    EXPECT_NEAR(p.z, 3.0, 1e-9);

    // The pivot is the local point that lands at position: (1,1,1) maps there instead of the origin.
    node.setPivot(Point3d(1, 1, 1));
    const auto pivot_at_position = node.matrix() * Point3d(1, 1, 1);
    EXPECT_NEAR(pivot_at_position.x, 1.0, 1e-9);
    EXPECT_NEAR(pivot_at_position.y, 2.0, 1e-9);
    EXPECT_NEAR(pivot_at_position.z, 3.0, 1e-9);
}

TEST(PositionAttitudeTransformTest, SetTransformTakesAnIsometryAndLeavesScaleAlone)
{
    PositionAttitudeTransform node;
    node.setScale(Vec3d(2, 2, 2));
    const Isometry3d pose(Point3d(4, 5, 6), Quatd(vn::math::PI_HALF, Vec3d(0, 1, 0)));
    node.setTransform(pose);

    EXPECT_EQ(node.position(), pose.translation);
    EXPECT_EQ(node.attitude(), pose.rotation);
    EXPECT_EQ(node.scale(), Vec3d(2, 2, 2));
    EXPECT_EQ(node.transform().translation, pose.translation);
    EXPECT_EQ(node.transform().rotation, pose.rotation);

    // Scale stays in the composed matrix: (1, 0, 0) -> (2, 0, 0), quarter turn about Y -> (0, 0, -2).
    const auto p = node.matrix() * Point3d(1, 0, 0);
    EXPECT_NEAR(p.x, 4.0, 1e-9);
    EXPECT_NEAR(p.y, 5.0, 1e-9);
    EXPECT_NEAR(p.z, 4.0, 1e-9);
}

TEST(PositionAttitudeTransformTest, NestedTransformsAccumulate)
{
    auto outer = vn::make_shared<PositionAttitudeTransform>();
    outer->setPosition(Point3d(1, 0, 0));
    auto inner = vn::make_shared<PositionAttitudeTransform>();
    inner->setPosition(Point3d(0, 2, 0));
    outer->addChild(inner);

    const auto p = inner->worldMatrix() * Point3d(0, 0, 0);
    EXPECT_NEAR(p.x, 1.0, 1e-9);
    EXPECT_NEAR(p.y, 2.0, 1e-9);
}

TEST(PositionAttitudeTransformTest, WorldBoxFollowsTheProperties)
{
    auto place = vn::make_shared<PositionAttitudeTransform>();
    place->addChild(geometryOf(*makeUnitTriangle()));

    place->setPosition(Point3d(10, 0, 0));
    Aabbd box = place->boundingBox();
    EXPECT_NEAR(box.min().x, 10.0, 1e-9);
    EXPECT_NEAR(box.max().x, 11.0, 1e-9);

    // Moving and scaling announces a stale box: the next ask is in world space again.
    place->setPosition(Point3d(0, 5, 0));
    place->setScale(Vec3d(2, 2, 2));
    box = place->boundingBox();
    EXPECT_NEAR(box.min().x, 0.0, 1e-9);
    EXPECT_NEAR(box.max().x, 2.0, 1e-9);
    EXPECT_NEAR(box.min().y, 5.0, 1e-9);
    EXPECT_NEAR(box.max().y, 7.0, 1e-9);
}

TEST(PositionAttitudeTransformTest, AnEditInvalidatesTheCollectedCommands)
{
    Scene scene;
    auto  root  = setIdentityRoot(scene);
    auto  place = vn::make_shared<PositionAttitudeTransform>();
    root->addChild(place);
    place->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"tri"));

    Camera cam;
    setupLookAtCamera(cam);

    scene.setContentFrame(1);
    const auto first = scene.collectDrawItems(&cam);
    ASSERT_EQ(first->size(), 1u);
    EXPECT_NEAR(((*first)[0].model_matrix * Point3d(0, 0, 0)).x, 0.0, 1e-9);
    EXPECT_EQ(scene.contentCollectCount(), 1u);

    place->setPosition(Point3d(1, 0, 0));
    scene.setContentFrame(2);
    const auto second = scene.collectDrawItems(&cam);
    ASSERT_EQ(second->size(), 1u);
    EXPECT_NEAR(((*second)[0].model_matrix * Point3d(0, 0, 0)).x, 1.0, 1e-9);
    EXPECT_EQ(scene.contentCollectCount(), 2u) << "a transform edit must end the memo";
}

// ============ AutoTransform (billboard) ============

TEST(AutoTransformTest, NoRotationIsThePlainPlacement)
{
    AutoTransform billboard;
    billboard.setPosition(Point3d(1, 2, 3));
    billboard.setRotation(Quatd(vn::math::PI_HALF, Vec3d(0, 0, 1)));
    billboard.setScale(Vec3d(2, 3, 4));
    billboard.setPivot(Point3d(1, 1, 1));

    PositionAttitudeTransform plain;
    plain.setPosition(Point3d(1, 2, 3));
    plain.setAttitude(Quatd(vn::math::PI_HALF, Vec3d(0, 0, 1)));
    plain.setScale(Vec3d(2, 3, 4));
    plain.setPivot(Point3d(1, 1, 1));

    EXPECT_TRUE(billboard.matrix().isEqual(plain.matrix(), 1e-12));

    Camera cam;
    setupLookAtCamera(cam);
    Mat4d world;
    EXPECT_EQ(billboard.viewPlacement(), nullptr) << "NoRotation must leave the view-independent path alone";
}

TEST(AutoTransformTest, ThePlacementKeepsItsIdentityUntilItsOwnFactsChange)
{
    // A bake takes the placement once per build and a publication compares two rows by the value's
    // IDENTITY (`RowOwn::Fold`) to know the select would read the same placement. That is only meaningful if an
    // unchanged node answers the same object and a changed one answers a fresh value whose facts are the new ones.
    AutoTransform billboard;
    EXPECT_EQ(billboard.viewPlacement(), nullptr) << "NoRotation without auto-scale has no per-view placement";

    billboard.setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
    const sptr<const ViewPlacement> first = billboard.viewPlacement();
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(billboard.viewPlacement().get(), first.get()) << "an unchanged node rebuilt its placement";
    EXPECT_EQ(billboard.viewPlacement().get(), first.get()) << "and it answers the same object every time, not a copy";

    billboard.setPosition(Point3d(1, 0, 0));
    const sptr<const ViewPlacement> moved = billboard.viewPlacement();
    ASSERT_NE(moved, nullptr);
    EXPECT_NE(moved.get(), first.get()) << "a moved node kept the previous placement value";

    // A FACT THE MATRIX DOES NOT HOLD IS ONE OF ITS FACTS TOO: the axis is part of the value, so it must move with it.
    billboard.setAxis(Vec3d(1, 0, 0));
    EXPECT_NE(billboard.viewPlacement().get(), moved.get()) << "an axis edit left the cached placement standing";

    // Re-stating every fact with the value it already holds is not an edit: the placement keeps its identity.
    const sptr<const ViewPlacement> stable = billboard.viewPlacement();
    billboard.setPosition(billboard.position());
    billboard.setRotation(billboard.rotation());
    billboard.setScale(billboard.scale());
    billboard.setPivot(billboard.pivot());
    billboard.setAutoRotateMode(billboard.autoRotateMode());
    billboard.setAxis(billboard.axis());
    billboard.setNormal(billboard.normal());
    billboard.setMinimumScale(billboard.minimumScale());
    billboard.setMaximumScale(billboard.maximumScale());
    EXPECT_EQ(billboard.viewPlacement().get(), stable.get()) << "same-value setters must not rebuild the placement";

    // Back to a view-independent mode answers null, never the stale value.
    billboard.setAutoRotateMode(AutoTransform::AutoRotateMode::NoRotation);
    EXPECT_EQ(billboard.viewPlacement(), nullptr);
}

TEST(AutoTransformTest, RotateToScreenCancelsTheCameraRotation)
{
    AutoTransform billboard;
    billboard.setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);

    // Camera on +X looking at the origin: the screen plane is YZ, so the billboard's local +Z must map to
    // world +X (the camera's backward axis).
    Camera cam;
    cam.lookAt(Vec3d(5, 0, 0), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam.setPerspective(60.0, 0.1, 100.0);
    cam.setAspect(1.0);

    Mat4d world;
    ASSERT_EQ(resolveView(billboard, Mat4d(), viewOf(cam), world), ViewDependence::View);

    const auto normal = world * Point3d(0, 0, 1) - world * Point3d(0, 0, 0);
    EXPECT_NEAR(normal.x, 1.0, 1e-9);
    EXPECT_NEAR(normal.y, 0.0, 1e-9);
    EXPECT_NEAR(normal.z, 0.0, 1e-9);

    // Rotation applied after the automatic orientation spins the billboard in its own plane.
    billboard.setRotation(Quatd(vn::math::PI_HALF, Vec3d(0, 0, 1)));
    ASSERT_EQ(resolveView(billboard, Mat4d(), viewOf(cam), world), ViewDependence::View);
    const auto spun = world * Point3d(1, 0, 0) - world * Point3d(0, 0, 0);
    EXPECT_NEAR(spun.x, 0.0, 1e-9);
    EXPECT_NEAR(spun.y, 1.0, 1e-9);
    EXPECT_NEAR(spun.z, 0.0, 1e-9);
}

TEST(AutoTransformTest, RotateToCameraPointsLocalZAtTheEye)
{
    AutoTransform billboard;
    billboard.setPosition(Point3d(1, 0, 0));
    billboard.setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToCamera);

    Camera cam;
    setupLookAtCamera(cam);
    Mat4d world;
    ASSERT_EQ(resolveView(billboard, Mat4d(), viewOf(cam), world), ViewDependence::View);

    const auto normal   = world * Point3d(0, 0, 1) - world * Point3d(0, 0, 0);
    const auto expected = (cam.eye() - Vec3d(1, 0, 0)).normalized();
    EXPECT_NEAR(normal.x, expected.x, 1e-9);
    EXPECT_NEAR(normal.y, expected.y, 1e-9);
    EXPECT_NEAR(normal.z, expected.z, 1e-9);
}

TEST(AutoTransformTest, ParentTranslationAndRotationReachTheBillboard)
{
    // OSG semantics: the parent transform is inherited; RotateToScreen cancels the parent's ROTATION in
    // world space, but its translation still places the billboard.
    auto parent = vn::make_shared<MatrixTransform>();
    parent->setMatrix(vn::math::translate(Vec3d(10, 0, 0)) * vn::math::rotate(Vec3d(0, 1, 0), vn::math::PI_HALF));
    auto billboard = vn::make_shared<AutoTransform>();
    billboard->setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
    parent->addChild(billboard);

    Camera cam;
    setupLookAtCamera(cam);
    Mat4d world;
    ASSERT_EQ(resolveView(*billboard, parent->worldMatrix(), viewOf(cam), world), ViewDependence::View);

    const auto origin = world * Point3d(0, 0, 0);
    EXPECT_NEAR(origin.x, 10.0, 1e-9) << "the parent translation places the billboard";
    const auto normal = world * Point3d(0, 0, 1) - origin;
    EXPECT_NEAR(normal.x, 0.0, 1e-9) << "the parent rotation is cancelled: the result faces the screen";
    EXPECT_NEAR(normal.z, 1.0, 1e-9);
}

TEST(AutoTransformTest, RotateToCameraUnderARotatedParentFacesTheEye)
{
    auto parent = vn::make_shared<MatrixTransform>();
    parent->setMatrix(vn::math::translate(Vec3d(1, 0, 0)) * vn::math::rotate(Vec3d(0, 1, 0), vn::math::PI_HALF));
    auto billboard = vn::make_shared<AutoTransform>();
    billboard->setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToCamera);
    parent->addChild(billboard);

    Camera cam;
    setupLookAtCamera(cam);
    Mat4d world;
    ASSERT_EQ(resolveView(*billboard, parent->worldMatrix(), viewOf(cam), world), ViewDependence::View);

    const auto origin = world * Point3d(0, 0, 0);
    const auto normal = world * Point3d(0, 0, 1) - origin;
    const auto to_eye = (cam.eye() - Vec3d(origin.x, origin.y, origin.z)).normalized();
    EXPECT_NEAR(normal.x, to_eye.x, 1e-9);
    EXPECT_NEAR(normal.y, to_eye.y, 1e-9);
    EXPECT_NEAR(normal.z, to_eye.z, 1e-9);
}

TEST(AutoTransformTest, RotateToAxisKeepsTheAxisFixedAndTurnsToTheEye)
{
    // Cylindrical billboard: the default axis is +Z and the front is -Y. A camera on +X must turn the
    // front to +X while leaving the local +Z axis exactly where it was.
    AutoTransform billboard;
    billboard.setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToAxis);

    Camera cam;
    cam.lookAt(Vec3d(5, 0, 0), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam.setPerspective(60.0, 0.1, 100.0);
    cam.setAspect(1.0);

    Mat4d world;
    ASSERT_EQ(resolveView(billboard, Mat4d(), viewOf(cam), world), ViewDependence::View);

    const auto origin = world * Point3d(0, 0, 0);
    const auto axis   = world * Point3d(0, 0, 1) - origin;
    EXPECT_NEAR(axis.x, 0.0, 1e-9) << "the rotation axis is fixed";
    EXPECT_NEAR(axis.y, 0.0, 1e-9);
    EXPECT_NEAR(axis.z, 1.0, 1e-9);

    const auto front = world * Point3d(0, -1, 0) - origin;
    EXPECT_NEAR(front.x, 1.0, 1e-9) << "the front turns toward the eye's projection";
    EXPECT_NEAR(front.y, 0.0, 1e-9);
    EXPECT_NEAR(front.z, 0.0, 1e-9);
}

TEST(AutoTransformTest, RotateToAxisUnderARotatedParentKeepsItsWorldAxis)
{
    auto parent = vn::make_shared<MatrixTransform>();
    parent->setMatrix(vn::math::rotate(Vec3d(0, 1, 0), vn::math::PI_HALF));
    auto billboard = vn::make_shared<AutoTransform>();
    billboard->setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToAxis);
    parent->addChild(billboard);

    Camera cam;
    setupLookAtCamera(cam);
    Mat4d world;
    ASSERT_EQ(resolveView(*billboard, parent->worldMatrix(), viewOf(cam), world), ViewDependence::View);

    const auto origin = world * Point3d(0, 0, 0);
    const auto axis   = world * Point3d(0, 0, 1) - origin;
    EXPECT_NEAR(axis.x, 1.0, 1e-9) << "the local Z axis follows the parent rotation";
    EXPECT_NEAR(axis.y, 0.0, 1e-9);
    EXPECT_NEAR(axis.z, 0.0, 1e-9);

    const auto front = world * Point3d(0, -1, 0) - origin;
    EXPECT_NEAR(front.x, 0.0, 1e-9) << "the front turns in the plane perpendicular to that world axis";
    EXPECT_NEAR(front.y, 0.0, 1e-9);
    EXPECT_NEAR(front.z, 1.0, 1e-9);
}

TEST(AutoTransformTest, AutoScaleCancelsAUniformParentScale)
{
    AutoTransform billboard;
    billboard.setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
    billboard.setAutoScaleToScreen(true);

    Camera cam;
    setupLookAtCamera(cam);
    const View view = viewOf(cam, Viewport{ 0, 0, 800, 600 });

    Mat4d plain_world;
    ASSERT_EQ(resolveView(billboard, Mat4d(), view, plain_world), ViewDependence::ViewAndViewport);

    auto parent = vn::make_shared<MatrixTransform>();
    parent->setMatrix(vn::math::scale(Vec3d(2, 2, 2)));
    Mat4d scaled_world;
    ASSERT_EQ(resolveView(billboard, parent->worldMatrix(), view, scaled_world), ViewDependence::ViewAndViewport);

    const auto height = [](const Mat4d& world) { return (world * Point3d(0, 1, 0) - world * Point3d(0, 0, 0)).length(); };
    EXPECT_NEAR(height(scaled_world), height(plain_world), 1e-9) << "the local scale is reduced by the same factor the parent adds";
}

TEST(AutoTransformTest, TwoViewsGetTheirOwnCommandMatrices)
{
    Scene scene;
    auto  root      = setIdentityRoot(scene);
    auto  billboard = vn::make_shared<AutoTransform>();
    billboard->setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
    billboard->addChild(makeTriangleNode(Vec3d(0, 0, 0), nullptr, u8"tri"));
    root->addChild(billboard);

    Camera front;
    setupLookAtCamera(front);
    Camera side;
    side.lookAt(Vec3d(5, 0, 0), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    side.setPerspective(60.0, 0.1, 100.0);
    side.setAspect(1.0);

    scene.setContentFrame(1);
    const auto front_commands = scene.collectDrawItems(&front);
    const auto side_commands  = scene.collectDrawItems(&side);
    ASSERT_EQ(front_commands->size(), 1u);
    ASSERT_EQ(side_commands->size(), 1u);

    const auto front_normal = (*front_commands)[0].model_matrix * Point3d(0, 0, 1) - (*front_commands)[0].model_matrix * Point3d(0, 0, 0);
    const auto side_normal  = (*side_commands)[0].model_matrix * Point3d(0, 0, 1) - (*side_commands)[0].model_matrix * Point3d(0, 0, 0);
    EXPECT_NEAR(front_normal.z, 1.0, 1e-9);
    EXPECT_NEAR(side_normal.x, 1.0, 1e-9);
    EXPECT_EQ(scene.contentCollectCount(), 2u) << "one list per view, as the memo key already states";
}

TEST(AutoTransformTest, AutoScaleKeepsAConstantPixelSize)
{
    AutoTransform billboard;
    billboard.setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
    billboard.setAutoScaleToScreen(true);

    Camera near_camera;
    near_camera.lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    near_camera.setPerspective(60.0, 0.1, 100.0);
    near_camera.setAspect(4.0 / 3.0);
    Camera far_camera;
    far_camera.lookAt(Vec3d(0, 0, 10), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    far_camera.setPerspective(60.0, 0.1, 100.0);
    far_camera.setAspect(4.0 / 3.0);

    const Viewport    viewport{ 0, 0, 800, 600 };
    const View near_view = viewOf(near_camera, viewport);
    const View far_view  = viewOf(far_camera, viewport);

    Mat4d near_world;
    Mat4d far_world;
    ASSERT_EQ(resolveView(billboard, Mat4d(), near_view, near_world), ViewDependence::ViewAndViewport);
    ASSERT_EQ(resolveView(billboard, Mat4d(), far_view, far_world), ViewDependence::ViewAndViewport);

    const auto screen_height = [](const View& view, const Mat4d& world) {
        const Mat4d   view_projection = view.viewProjection();
        const Point3d bottom          = view_projection * (world * Point3d(0, 0, 0));
        const Point3d top             = view_projection * (world * Point3d(0, 1, 0));
        return std::abs(top.y - bottom.y) * static_cast<double>(view.viewport.height) * 0.5;
    };

    const double near_pixels = screen_height(near_view, near_world);
    const double far_pixels  = screen_height(far_view, far_world);
    EXPECT_NEAR(near_pixels, far_pixels, 1e-9) << "the same local height covers the same pixels at both distances";
    EXPECT_NEAR(near_pixels, 1.0 / 0.48, 1e-9) << "OSG's reference: a local radius of 0.48 is one pixel";
}

TEST(AutoTransformTest, AutoScaleClampsToTheConfiguredRange)
{
    AutoTransform billboard;
    billboard.setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
    billboard.setAutoScaleToScreen(true);
    billboard.setMinimumScale(0.5);
    billboard.setMaximumScale(0.5);

    Camera cam;
    setupLookAtCamera(cam);
    const View view = viewOf(cam, Viewport{ 0, 0, 800, 600 });
    Mat4d             world;
    ASSERT_EQ(resolveView(billboard, Mat4d(), view, world), ViewDependence::ViewAndViewport);

    const auto height = (world * Point3d(0, 1, 0) - world * Point3d(0, 0, 0)).length();
    EXPECT_NEAR(height, 0.5, 1e-9);
}

TEST(AutoTransformTest, AutoScaleWithoutAViewportKeepsTheAuthoredScale)
{
    AutoTransform billboard;
    billboard.setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
    billboard.setAutoScaleToScreen(true);
    billboard.setScale(Vec3d(2, 3, 4));

    Camera cam;
    setupLookAtCamera(cam);
    const View view = viewOf(cam); // no viewport

    Mat4d world;
    ASSERT_EQ(resolveView(billboard, Mat4d(), view, world), ViewDependence::View);
    const auto height = (world * Point3d(0, 1, 0) - world * Point3d(0, 0, 0)).length();
    EXPECT_NEAR(height, 3.0, 1e-9) << "the authored Y scale is the fallback";
}

TEST(AutoTransformTest, TwoViewportsGetTheirOwnCommandMatrices)
{
    Scene scene;
    auto  root      = setIdentityRoot(scene);
    auto  billboard = vn::make_shared<AutoTransform>();
    billboard->setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
    billboard->setAutoScaleToScreen(true);
    billboard->addChild(makeTriangleNode(Vec3d(0, 0, 0), nullptr, u8"tri"));
    root->addChild(billboard);

    Camera cam;
    setupLookAtCamera(cam);
    const Viewport large{ 0, 0, 800, 600 };
    const Viewport small{ 0, 0, 400, 300 };

    scene.setContentFrame(1);
    const auto large_commands = scene.collectDrawItems(&cam, kAllLayers, &large);
    const auto small_commands = scene.collectDrawItems(&cam, kAllLayers, &small);
    ASSERT_EQ(large_commands->size(), 1u);
    ASSERT_EQ(small_commands->size(), 1u);

    const auto height = [](const DrawItem& command) {
        return (command.model_matrix * Point3d(0, 1, 0) - command.model_matrix * Point3d(0, 0, 0)).length();
    };
    EXPECT_NEAR(height((*small_commands)[0]), 2.0 * height((*large_commands)[0]), 1e-9) << "half the pixels need twice the world scale";
    EXPECT_EQ(scene.contentCollectCount(), 2u) << "the viewport is part of the memo key";
}

TEST(AutoTransformTest, TheBoundingBoxCoversEveryOrientation)
{
    auto billboard = vn::make_shared<AutoTransform>();
    billboard->setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
    billboard->setPosition(Point3d(10, 0, 0));
    billboard->addChild(geometryOf(*makeUnitTriangle()));

    // The unit triangle's local box is [0,1]^2, so the sphere around the origin has radius sqrt(2): the
    // conservative box must cover that in every direction.
    const double radius = std::sqrt(2.0);
    Aabbd        box    = billboard->boundingBox();
    EXPECT_NEAR(box.min().x, 10.0 - radius, 1e-9);
    EXPECT_NEAR(box.max().x, 10.0 + radius, 1e-9);
    EXPECT_NEAR(box.min().y, -radius, 1e-9);
    EXPECT_NEAR(box.max().y, radius, 1e-9);

    // The node's own scale is part of the covered sphere: doubling it doubles the radius.
    billboard->setScale(Vec3d(2, 2, 2));
    box = billboard->boundingBox();
    EXPECT_NEAR(box.min().x, 10.0 - 2.0 * radius, 1e-9);
    EXPECT_NEAR(box.max().x, 10.0 + 2.0 * radius, 1e-9);
}

TEST(GroupTest, ReParentDetachesFromOldParent)
{
    auto first  = vn::make_shared<Group>();
    auto second = vn::make_shared<Group>();
    auto child  = vn::make_shared<Node>();
    first->addChild(child);
    second->addChild(child);

    EXPECT_EQ(first->children().size(), 0u);
    EXPECT_EQ(second->children().size(), 1u);
    EXPECT_EQ(second->children()[0].get(), child.get());
    EXPECT_EQ(child->parent(), second.get());
}

TEST(SceneTest, CollectCommandsBakesNestedWorldMatrix)
{
    Scene scene;
    auto  root = vn::make_shared<MatrixTransform>();
    root->setMatrix(vn::math::translate(Vec3d(0, 0, -5)));
    auto holder = makeTriangleNode(Vec3d(0, 0, 0), nullptr, u8"tri");
    root->addChild(holder);
    scene.setRoot(root);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    // The command's model matrix is the folded world transform of the leaf.
    const auto origin = commands[0].model_matrix * vn::math::Point3d(0, 0, 0);
    EXPECT_NEAR(origin.x, 0.0, 1e-9);
    EXPECT_NEAR(origin.y, 0.0, 1e-9);
    EXPECT_NEAR(origin.z, -5.0, 1e-9);
}

TEST(GeometryTest, CountsStayDataStatsUnderPointsTopology)
{
    // Topology lives on StateNode render state, NOT on the geometry data:
    // The vertex count is a pure data statistic and does not change when the PRIMITIVE states another
    // topology: topology is the data's word (see Primitive.hpp), and the count comes from the positions.
    auto geom = geometryOf(*makeUnitTriangle()); // 3 vertices
    EXPECT_EQ(geom->vertexCount(), 3u);

    Scene scene;
    auto  holder = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri");
    scene.setRoot(holder);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    // The topology is the geometry's PRIMITIVE, and restating it changes the draw's identity while the data
    // counts stay: this is the pair of facts the old StateNode spelling used to blur.
    ASSERT_EQ(commands[0].primitive_index, 0u);
    ASSERT_NE(commands[0].primitive(), nullptr);
    EXPECT_EQ(commands[0].primitive()->topology, Topology::Triangles);

    Primitive points = *commands[0].primitive();
    points.topology  = Topology::Points;
    commands[0].geometry->setPrimitive(0U, std::move(points));
    commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    ASSERT_NE(commands[0].primitive(), nullptr);
    EXPECT_EQ(commands[0].primitive()->topology, Topology::Points);
    EXPECT_EQ(commands[0].geometry->vertexCount(), 3u) << "the vertex count is a data statistic";
}

TEST(ShaderProgramTest, AggregatesStages)
{
    ShaderProgram program;
    program.setName(u8"custom");
    EXPECT_EQ(program.name(), u8"custom");
    EXPECT_EQ(program.stageCount(), 0u);
    EXPECT_TRUE(program.stages().empty());

    ShaderStage vs;
    vs.type   = ShaderStageType::Vertex;
    vs.source = u8"#version 450\nvoid main(){ gl_Position = vec4(0.0); }\n";
    program.addStage(vs);

    ShaderStage fs;
    fs.type       = ShaderStageType::Fragment;
    fs.source     = u8"#version 450\nvoid main(){ outColor = vec4(1.0); }\n";
    fs.entryPoint = u8"custom_main";
    program.addStage(fs);

    EXPECT_EQ(program.stageCount(), 2u);
    ASSERT_NE(program.stage(0), nullptr);
    EXPECT_EQ(program.stage(0)->type, ShaderStageType::Vertex);
    EXPECT_EQ(program.stage(0)->entryPoint, u8"main");
    EXPECT_FALSE(program.stage(0)->source.empty());
    ASSERT_NE(program.stage(1), nullptr);
    EXPECT_EQ(program.stage(1)->type, ShaderStageType::Fragment);
    EXPECT_EQ(program.stage(1)->entryPoint, u8"custom_main");
    EXPECT_EQ(program.stage(99), nullptr);

    const auto& all = program.stages();
    ASSERT_EQ(all.size(), 2u);
    EXPECT_EQ(all[0].source, vs.source);
}

TEST(ShaderProgramTest, StageEditsAnnounceOnlyRealChanges)
{
    ShaderProgram program;
    const ShaderStage vs{ ShaderStageType::Vertex, u8"#version 450\nvoid main() { gl_Position = vec4(0.0); }\n", u8"main" };
    const ShaderStage fs{ ShaderStageType::Fragment, u8"#version 450\nvoid main() {}\n", u8"main" };

    EXPECT_EQ(program.revision(), 0u);
    program.clearStages();
    EXPECT_EQ(program.revision(), 0u) << "clearing an empty stage list changes nothing";

    program.addStage(vs);
    EXPECT_EQ(program.revision(), 1u);
    program.setStage(0u, vs);
    EXPECT_EQ(program.revision(), 1u) << "re-stating the same stage is a no-op";
    program.setStage(0u, fs);
    EXPECT_EQ(program.revision(), 2u) << "a changed stage is one content edit";
    EXPECT_THROW(program.setStage(2u, vs), std::out_of_range);

    program.replaceStages({ fs });
    EXPECT_EQ(program.revision(), 2u) << "an equal stage list is a no-op";
    program.replaceStages({ vs, fs });
    EXPECT_EQ(program.revision(), 3u);
    program.replaceStages({ vs, fs });
    EXPECT_EQ(program.revision(), 3u);

    program.clearStages();
    EXPECT_EQ(program.revision(), 4u);
    program.clearStages();
    EXPECT_EQ(program.revision(), 4u);
    EXPECT_TRUE(program.stages().empty());
}

TEST(GeometryTest, BumpRevisionMovesForwardFromWhereverItIs)
{
    Geometry geometry;
    EXPECT_EQ(geometry.revision(), 0u);

    // One call reports one edit, whatever the counter currently holds — a host that does not keep the
    // number itself (the whole reason setRevision(revision() + 1) was written by hand at every call site).
    geometry.bumpRevision();
    EXPECT_EQ(geometry.revision(), 1u);
    geometry.setRevision(41u);
    geometry.bumpRevision();
    EXPECT_EQ(geometry.revision(), 42u);

    // And the counter cannot be LOWERED: a backwards report is refused, and a bumper cannot get it wrong.
    EXPECT_THROW(geometry.setRevision(41u), std::invalid_argument);
    EXPECT_EQ(geometry.revision(), 42u);
    for (int i = 0; i < 3; ++i) {
        geometry.bumpRevision();
    }
    EXPECT_EQ(geometry.revision(), 45u);
}

TEST(GeometryTest, ProgramSlotDefaultsNull)
{
    Geometry geom;
    EXPECT_EQ(geom.program(), nullptr);

    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"flat-red");
    geom.setProgram(program);
    EXPECT_EQ(geom.program(), program.get());

    geom.setProgram(nullptr);
    EXPECT_EQ(geom.program(), nullptr);
}

TEST(MeshTest, AabbCacheFromPositions)
{
    auto mesh = makeUnitTriangle();
    // Cache starts empty (inverted sentinel) until set or computed.
    EXPECT_FALSE(mesh->aabb().isValid());
    EXPECT_TRUE(mesh->aabb().isEmpty());

    const Aabbf box = mesh->computeAabb();
    EXPECT_TRUE(box.isValid());
    EXPECT_FLOAT_EQ(box.min().x, 0.0f);
    EXPECT_FLOAT_EQ(box.min().y, 0.0f);
    EXPECT_FLOAT_EQ(box.min().z, 0.0f);
    EXPECT_FLOAT_EQ(box.max().x, 1.0f);
    EXPECT_FLOAT_EQ(box.max().y, 1.0f);
    EXPECT_FLOAT_EQ(box.max().z, 0.0f);
    // computeAabb caches the result for aabb().
    EXPECT_TRUE(mesh->aabb() == box);
}

TEST(MeshTest, AabbCacheManualSet)
{
    auto        mesh = makeUnitTriangle();
    const Aabbf custom(-2.0f, -3.0f, -4.0f, 5.0f, 6.0f, 7.0f);
    mesh->setAabb(custom);
    EXPECT_TRUE(mesh->aabb() == custom);

    // A manual box describes the vertices it was given; once the vertices move it is no longer evidence, so the cache
    // is cleared instead of reporting a box that does not match the storage.
    mesh->setPositions({ vn::math::Vec3f(9.0f, 9.0f, 9.0f) });
    EXPECT_FALSE(mesh->aabb().isValid());
    EXPECT_FLOAT_EQ(mesh->computeAabb().max().x, 9.0f);
}

TEST(MeshTest, AttributesSharedOnBase)
{
    auto mesh = makeUnitTriangle();
    EXPECT_EQ(mesh->vertexCount(), 3u);
    EXPECT_EQ(mesh->positions().size(), 3u);
    EXPECT_EQ(mesh->triangleCount(), 1u);

    // Position/normal/texcoord storage lives on the Mesh base.
    mesh->setPositions({ vn::math::Vec3f(0, 0, 0), vn::math::Vec3f(2, 0, 0), vn::math::Vec3f(0, 2, 0) });
    EXPECT_EQ(mesh->vertexCount(), 3u);
    EXPECT_EQ(mesh->positions()[1].x, 2.0f);

    mesh->setNormals({ vn::math::Vec3f(0, 0, 1), vn::math::Vec3f(0, 0, 1), vn::math::Vec3f(0, 0, 1) });
    EXPECT_EQ(mesh->normals().size(), 3u);
}

TEST(MeshTest, ColorsAreOptionalAndSharedLikeTheOtherAttributes)
{
    auto mesh = makeUnitTriangle();

    // Absent by DEFAULT, and absent is the EMPTY array on a handle that always exists - the same contract
    // normals and texcoords follow, so no consumer has to tell "null buffer" from "no data".
    EXPECT_TRUE(mesh->colors().empty());
    ASSERT_NE(mesh->colorsBuffer(), nullptr);
    EXPECT_EQ(mesh->colorsBuffer()->size(), 0u);

    // Four linear RGBA scalars per vertex; alpha is the per-vertex opacity.
    mesh->setColors({ vn::math::Vec4f(1.0f, 0.0f, 0.0f, 1.0f), vn::math::Vec4f(0.0f, 1.0f, 0.0f, 0.5f), vn::math::Vec4f(0.0f, 0.0f, 1.0f, 0.25f) });

    ASSERT_EQ(mesh->colors().size(), 3u);
    EXPECT_FLOAT_EQ(mesh->colors()[1].y, 1.0f);
    EXPECT_FLOAT_EQ(mesh->colors()[2].w, 0.25f);

    // ONE allocation: the typed view and the scalar run a consumer uploads are the same bytes.
    const auto shared = mesh->colorsBuffer();
    ASSERT_NE(shared, nullptr);
    EXPECT_EQ(shared->size(), 3u * vn::models::Mesh::kVec4Components);
    EXPECT_EQ(shared->data(), reinterpret_cast<const float*>(mesh->colors().data()));
    EXPECT_EQ(shared->bytes().size(), 3u * sizeof(vn::math::Vec4f));

    // An empty array REMOVES the colours: "none" is one state however it was reached.
    mesh->setColors({});
    EXPECT_TRUE(mesh->colors().empty());
    EXPECT_EQ(mesh->colorsBuffer()->size(), 0u);
}

TEST(MeshTest, AttributeStorageIsSharedNotCopied)
{
    sptr<vn::models::TriangleMesh> mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f) });

    // A second consumer (the renderer, here just a holder) takes the shareable handle rather than a copy.
    const auto shared = mesh->positionsBuffer();
    EXPECT_EQ(shared->size(), 2u * vn::models::Mesh::kVec3Components);
    // One allocation, not two: the typed mesh view and the scalar run the holder reads are the same bytes.
    EXPECT_EQ(shared->data(), reinterpret_cast<const float*>(mesh->positions().data()));
    EXPECT_EQ(shared->bytes().size(), 2u * sizeof(vn::math::Vec3f));

    // Replacing the positions installs NEW storage; the holder keeps reading the bytes it took.
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(2.0f, 0.0f, 0.0f) });
    EXPECT_EQ(shared->size(), 2u * vn::models::Mesh::kVec3Components) << "the old handle still describes the old storage";
    EXPECT_NE(shared.get(), mesh->positionsBuffer().get());
    EXPECT_FLOAT_EQ(mesh->positions()[2].x, 2.0f);

    // The index buffer is shared the same way.
    mesh->setIndices({ 0u, 1u, 2u });
    const auto indices = mesh->indicesBuffer();
    ASSERT_NE(indices, nullptr);
    EXPECT_EQ(indices->size(), 3u);
    EXPECT_EQ(indices->data(), mesh->indices().data());
}

TEST(MeshTest, ASetterInstallsNewStorageInsteadOfEdittingIt)
{
    // One edit is one SET. Nothing in the mesh mutates a buffer it already handed out, so a setter needs no
    // announcement: the buffer it installs is a new object, and a cache keyed on (buffer, revision) sees a new key.
    sptr<vn::models::TriangleMesh> mesh = vn::make_shared<vn::models::TriangleMesh>();
    const auto                              first_positions = mesh->positionsBuffer();
    ASSERT_NE(first_positions, nullptr);
    EXPECT_EQ(mesh->indicesBuffer(), nullptr) << "sequential triangles expose no index buffer";

    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f) });
    EXPECT_NE(mesh->positionsBuffer().get(), first_positions.get()) << "a setter installs a new buffer";
    EXPECT_EQ(mesh->positionsBuffer()->revision(), 0u);

    mesh->setIndices({ 0u, 1u, 1u });
    const auto indices = mesh->indicesBuffer();
    ASSERT_NE(indices, nullptr);
    EXPECT_EQ(indices->revision(), 0u);

    mesh->setIndices({});
    EXPECT_EQ(mesh->indicesBuffer(), nullptr) << "an empty index array is the sequential form again";
}

TEST(GeometryTest, BoundingBoxComputedFromBuffers)
{
    // The converter fills the geometry's buffers; the box derives from them.
    auto        geom = geometryOf(*makeUnitTriangle());
    const Aabbd box  = geom->boundingBox();
    EXPECT_TRUE(box.isValid());
    EXPECT_NEAR(box.min().x, 0.0, 1e-9);
    EXPECT_NEAR(box.min().y, 0.0, 1e-9);
    EXPECT_NEAR(box.min().z, 0.0, 1e-9);
    EXPECT_NEAR(box.max().x, 1.0, 1e-9);
    EXPECT_NEAR(box.max().y, 1.0, 1e-9);
    EXPECT_NEAR(box.max().z, 0.0, 1e-9);
}

// ============ RenderTarget ============

TEST(RenderTargetTest, OffscreenDescription)
{
    RenderTarget rt;
    EXPECT_FALSE(rt.isValid());
    EXPECT_FALSE(rt.hasColor());
    EXPECT_FALSE(rt.hasDepth());
    EXPECT_FALSE(rt.colorFormat().has_value());
    EXPECT_FALSE(rt.depthFormat().has_value()) << "no depth attachment is absence, not a default format";

    rt.setSize(320, 240);
    rt.attachColor(RenderTarget::ColorFormat::RGBA8);
    rt.attachDepth(RenderTarget::DepthFormat::D24);

    EXPECT_TRUE(rt.hasColor());
    EXPECT_TRUE(rt.hasDepth());
    EXPECT_EQ(rt.colorFormat(), std::optional<RenderTarget::ColorFormat>{ RenderTarget::ColorFormat::RGBA8 });
    EXPECT_EQ(rt.depthFormat(), std::optional<RenderTarget::DepthFormat>{ RenderTarget::DepthFormat::D24 });
    EXPECT_TRUE(rt.isValid());
    EXPECT_EQ(rt.width(), 320);
    EXPECT_EQ(rt.height(), 240);

    // Zero-size target is never usable, even with attachments attached.
    rt.setSize(0, 0);
    EXPECT_FALSE(rt.isValid());
}

TEST(RenderTargetTest, AStatedProjectionIsOptionalAndIdentityIsAValue)
{
    RenderTarget rt;
    EXPECT_FALSE(rt.producerViewProjection().has_value()) << "unset is absence, not the identity matrix";

    rt.setProducerViewProjection(Mat4d{});
    ASSERT_TRUE(rt.producerViewProjection().has_value());
    EXPECT_TRUE(rt.producerViewProjection()->isEqual(Mat4d{}, 1e-12)) << "a stated identity is a projection";
}

TEST(RenderTargetTest, MultipleColorAttachments)
{
    RenderTarget rt;
    EXPECT_EQ(rt.colorCount(), 0);
    EXPECT_FALSE(rt.hasColor());
    // Out-of-range format access is absence, not a fallback format.
    EXPECT_FALSE(rt.colorFormat(0).has_value());

    // A G-buffer / MRT target: several colour attachments, one per texture.
    rt.setSize(640, 360);
    rt.attachColor(RenderTarget::ColorFormat::RGBA8);   // att 0: albedo
    rt.attachColor(RenderTarget::ColorFormat::RGBA16F); // att 1: normal
    rt.attachColor(RenderTarget::ColorFormat::RGBA32F); // att 2: view position
    rt.attachDepth(RenderTarget::DepthFormat::D24);

    EXPECT_TRUE(rt.hasColor());
    EXPECT_EQ(rt.colorCount(), 3);
    EXPECT_EQ(rt.colorFormat(), std::optional<RenderTarget::ColorFormat>{ RenderTarget::ColorFormat::RGBA8 }); // attachment 0 unchanged
    EXPECT_EQ(rt.colorFormat(0), std::optional<RenderTarget::ColorFormat>{ RenderTarget::ColorFormat::RGBA8 });
    EXPECT_EQ(rt.colorFormat(1), std::optional<RenderTarget::ColorFormat>{ RenderTarget::ColorFormat::RGBA16F });
    EXPECT_EQ(rt.colorFormat(2), std::optional<RenderTarget::ColorFormat>{ RenderTarget::ColorFormat::RGBA32F });
    // Out-of-range index is absence.
    EXPECT_FALSE(rt.colorFormat(3).has_value());
    EXPECT_FALSE(rt.colorFormat(-1).has_value());
    EXPECT_TRUE(rt.hasDepth());
    EXPECT_TRUE(rt.isValid());

    // EVERY CHANNEL COUNT IS A TARGET FORMAT (see the enum's note: `channels x family`, no three-channel value). The
    // fragment output is a vec4 whatever the attachment keeps, so a mask or a velocity buffer is the same shape here.
    const std::array<RenderTarget::ColorFormat, 6> narrow{
        RenderTarget::ColorFormat::R8,    RenderTarget::ColorFormat::RG8,  RenderTarget::ColorFormat::R16F,
        RenderTarget::ColorFormat::RG16F, RenderTarget::ColorFormat::R32F, RenderTarget::ColorFormat::RG32F
    };
    RenderTarget product;
    product.setSize(64, 64);
    for (const RenderTarget::ColorFormat format : narrow) {
        product.attachColor(format);
    }
    EXPECT_EQ(product.colorCount(), static_cast<int>(narrow.size()));
    for (std::size_t index = 0; index < narrow.size(); ++index) {
        EXPECT_EQ(product.colorFormat(static_cast<int>(index)), std::optional<RenderTarget::ColorFormat>{ narrow[index] });
    }
    EXPECT_TRUE(product.isValid());
}

// ============ RenderEngine ============

/**
 * @brief Recording backend that counts calls for verification.
 */
class MockBackend : public RenderBackend {
  public:
    /**
     * @brief The WINDOW HALF of this double (see RenderDevice::createSurfaceTarget): what the engine forwarded to the target (a window announcement, a size)
     *   and the presents it drove. Frame cases count the present through it, and a double that wants no window half at all flips `has_surface` below.
     */
    class MockSurface : public WindowPresentTarget {
      public:
        void setWindowHandle(vn::windowing::NativeWindowHandle handle) override
        {
            adopted_handle = handle;
            handle_sets.push_back(handle);
        }

        vn::windowing::NativeWindowHandle nativeHandle() const override
        {
            return adopted_handle;
        }

        void resize(int width, int height) override
        {
            ++resize_calls;
            last_surface_width  = width;
            last_surface_height = height;
        }

        PresentOutcome present() override
        {
            ++present_calls;
            return present_outcome;
        }

      public:
        /// What this target answers (a case that wants a lost frame makes it answer Lost).
        PresentOutcome                        present_outcome      = PresentOutcome::Presented;
        int                                   present_calls        = 0;
        int                                   resize_calls         = 0;
        int                                   last_surface_width   = 0;
        int                                   last_surface_height  = 0;
        vn::windowing::NativeWindowHandle     adopted_handle{};
        std::vector<vn::windowing::NativeWindowHandle> handle_sets;
    };

    bool ok = false;
    /// Whether this double answers initialized() with true (see RenderDevice::initialized): the device is BORROWED
    /// by an engine, so a double that stands for a device its creator brought up is up from the start.
    bool up = true;

    /**
     * @brief Emits one diagnostic through the backend contract (test hook for the engine's sink pass-through; reportDiagnostic is protected).
     */
    void emitDiagnostic(DiagnosticSeverity severity, DiagnosticCategory category, const vn::String& message)
    {
        reportDiagnostic(severity, category, message);
    }

    /// Whether this double hands a window half out at all (see RenderDevice::createSurfaceTarget): TRUE by
    /// default (a frame test is about a device that presents through a window, and the present is one of the
    /// witnesses below). A double that wants none flips `has_surface`.
    bool        has_surface = true;
    MockSurface surface_half;
    /// How many targets were asked for (see createSurfaceTarget), and the one this double handed out.
    int target_creations = 0;

    [[nodiscard]] SurfaceTargetResult createSurfaceTarget(vn::windowing::NativeWindowHandle native_handle) override
    {
        ++target_creations;
        if (!has_surface) {
            return SurfaceTargetResult(SurfaceTargetStatus::NoPresentation, nullptr); // a device that presents nothing answers silently.
        }
        surface_half.setWindowHandle(native_handle);
        return SurfaceTargetResult(SurfaceTargetStatus::Ok, &surface_half);
    }

    /**
     * @brief The frame half of this double is the double itself (see RenderDevice::executor).
     */
    RenderFrameExecutor& executor() override
    {
        return *this;
    }

    int render_calls = 0;
    int clear_calls  = 0;
    /// Policy of the last clear the frame stated, so a test can assert WHAT the pass asked for.
    AttachmentPolicy last_clear_policy{};
    int           viewport_sets = 0;
    /// The view the last content draw was projected with (the frame's VALUE: a frame no longer names a Camera).
    CameraSnapshot last_camera{};
    /// Camera of every content draw the frame carried, in run order (a pass' own camera, not just the last one).
    std::vector<CameraSnapshot> render_cameras;
    /// How many commands every content draw carried, in run order (next to render_cameras): after a frame
    /// that ran several passes this says which pass drew what.
    std::vector<std::size_t> draw_item_counts;
    int                      last_viewport[4] = { 0, 0, 0, 0 };
    // Programs of the commands of the last content draw (per command).
    std::vector<sptr<const ShaderProgramDescription>> last_programs;
    // Rasterisation mode of the commands of the last content draw (per command).
    std::vector<PolygonMode> last_polygon_modes;
    /// The EFFECTIVE point size of every command, resolved the same way (see last_polygon_modes).
    std::vector<float> last_point_sizes;
    /// The EFFECTIVE line width of every command, resolved the same way.
    std::vector<float>                 last_line_widths;
    int                                light_sets                   = 0;
    std::size_t                        last_light_count             = 0;
    /// The first light of the last announcement, AS A VALUE (a frame carries no Light object any more).
    std::optional<vn::graphics::LightValue> last_light;
    int                                default_content_program_sets = 0;
    sptr<const ShaderProgram> last_default_content_program;
    /// How many frame drivers the engine borrowed and returned (see RenderDevice::createFrameDriver). This double IS
    /// its own executor, which is the default shape: one driver per device.
    int sessions_created  = 0;
    int sessions_released = 0;

    bool initialize() override
    {
        ok = true;
        return true;
    }

    /**
     * @brief The lifecycle of the BORROWED device (see RenderDevice::initialized): a double is up unless a case says otherwise, because an engine attaches to a
     *   device its creator brought up and never brings one up itself. A case that wants the "not up" report flips `up` before the attach.
     */
    bool initialized() const noexcept override
    {
        return up;
    }

    void setDefaultContentProgram(sptr<const ShaderProgram> program) override
    {
        last_default_content_program = std::move(program);
        ++default_content_program_sets;
    }

    [[nodiscard]] RenderFrameExecutor* createFrameDriver() override
    {
        ++sessions_created;
        return this;
    }

    void releaseFrameDriver(RenderFrameExecutor& session) override
    {
        (void)session;
        ++sessions_released;
    }

    void shutdown() override
    {
        ok = false;
    }

    void setRenderTarget(RenderTarget* target) override
    {
        target_history.push_back(target);
    }

    std::vector<RenderTarget*>             target_history;
    int                                    pass_input_sets = 0;
    std::vector<vn::graphics::ImageSource> last_pass_inputs;

    /// The pass' own state, as the frame states it (see PassDraw::state).
    vn::graphics::PassRenderState pass_state{};
    /// What each command of the last content draw AUTHORS for its rasterisation mode (unset = "the content said
    /// nothing"): next to last_polygon_modes, which is what the pass state makes of it.
    std::vector<std::optional<vn::graphics::PolygonMode>> last_commands_authored_polygon_modes;
    int                                                   program_draws       = 0;
    RenderTarget*                                         last_program_source = nullptr;
    sptr<const ShaderProgramDescription>                  last_program;
    CameraSnapshot                                        last_program_camera{};
    /// What this double reports for RenderDevice::capabilities: off-screen targets TRUE by default, because
    /// the double honours every target it is handed (a pass test is not asking about target support).
    /// A test that wants the other answer flips this and the engine reports the pipeline it cannot serve.
    bool supports_targets                                                     = true;
    /// The FEATURES this double answers (see Capabilities::features).
    std::uint32_t capability_features                                         = 0;
    /// The LIMITS this double answers (see Capabilities).
    float         capability_max_anisotropy                                   = 1.0F;
    std::uint32_t capability_max_samples                                      = 1;
    std::uint32_t capability_max_color_attachments                            = 1;
    /// Generous by default for the same reason as `supports_targets`: the double honours every target it is handed, and
    /// a build that pre-checks `Capabilities::limits::max_target_extent` (see validateOffscreenShape) would otherwise
    /// refuse every off-screen recipe on a double that never meant to say 1 pixel.
    std::uint32_t capability_max_target_extent                                = 16384;

    Capabilities capabilities() const noexcept override
    {
        return Capabilities{
            .render_targets = supports_targets,
            .features       = Features{ .bits = capability_features },
            .limits         = Limits{ .max_anisotropy        = capability_max_anisotropy,
                                       .max_samples           = capability_max_samples,
                                       .max_color_attachments = capability_max_color_attachments,
                                       .max_target_extent     = capability_max_target_extent }
        };
    }

    /// The pass identities the frame named, in RUN ORDER (see FrameDescription::Pass::pass): what the engine's
    /// compile decided, as the backend sees it. `entries` counts the passes walked, and `entries_closed` how many
    /// of them the walk finished - equal once a frame is over, which is what makes "every entry is consumed" (and
    /// not silently dropped) checkable.
    std::vector<const RenderPass*> pass_entries;
    int                            entries        = 0;
    int                            entries_closed = 0;
    /// How many pass entries carried an order, and the order of every entry, in run order.
    int              order_sets                   = 0;
    std::vector<int> orders;

    /// How many frames were handed over (one executeFrame per frame the engine ran, see RenderFrameExecutor),
    /// and what each of them named as the target its default framebuffer resolves to (the area's target, or
    /// nullptr for a frame that presents nowhere).
    int                         frames_executed = 0;
    std::vector<PresentTarget*> present_targets;

    /**
     * @brief THE FRAME, WALKED BY THIS DOUBLE (see RenderFrameExecutor::executeFrame): one entry per pass, in run order - the identity, the order, the resolved
     *   inputs, then everything the pass issues (its target, the viewport / clear / state it stated, and each of its draws with the lights that belong to it).
     *   Every witness below is filled from HERE, which is what makes the other cases' assertions ("the backend was handed this clear", "this camera drew") read
     *   as "the engine's frame value said so".
     */
    PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
    {
        ++frames_executed;
        present_targets.push_back(present_to);
        for (const FrameDescription::Pass& entry : frame.passes) {
            if (entry.pass == nullptr) {
                continue; // a frame's entry always names a pass; a null one is nothing to run
            }
            ++entries;
            pass_entries.push_back(entry.pass);
            ++order_sets;
            orders.push_back(entry.order);
            ++pass_input_sets;
            last_pass_inputs.assign(entry.inputs.begin(), entry.inputs.end());
            if (entry.draw.has_value()) {
                consume(*entry.draw);
            }
            ++entries_closed;
        }
        // THE FRAME'S TAIL is this executor's (see RenderFrameExecutor::executeFrame): it presents through the target
        // the frame named, so a case's `present_calls` witness stays exactly one per frame the engine ran.
        return present_to != nullptr ? present_to->present() : PresentOutcome::Skipped;
    }

  private:
    /**
     * @brief Records one pass' own facts and its draw packets (the inside of the walk above).
     */
    void consume(const PassDraw& description)
    {
        target_history.push_back(description.target);
        if (description.viewport.has_value()) {
            ++viewport_sets;
            last_viewport[0] = description.viewport->x;
            last_viewport[1] = description.viewport->y;
            last_viewport[2] = description.viewport->width;
            last_viewport[3] = description.viewport->height;
        }
        if (description.attachment_policy.has_value()) {
            ++clear_calls;
            last_clear_policy = *description.attachment_policy;
        }
        pass_state = description.state;
        for (const DrawPacket& draw : description.packets) {
            if (draw.light_values != nullptr) {
                ++light_sets;
                last_light_count = draw.light_values->size();
                last_light       = draw.light_values->empty() ? std::nullopt : std::optional<vn::graphics::LightValue>{ draw.light_values->values().front() };
            }
            if (!draw.view.camera.present) {
                continue; // a draw packet with no view is no call at all
            }
            if (draw.kind == DrawKind::Fullscreen) {
                ++program_draws;
                last_program_source = draw.source;
                last_program        = draw.program_description;
                last_program_camera = draw.view.camera;
            }
            else if (draw.commands != nullptr) {
                consumeCommands(*draw.commands, draw.view.camera, description.program_override_description);
            }
        }
    }

    /**
     * @brief Records one content draw packet's commands (the scene kind of the two).
     *
     * The pass' program override is applied here, exactly as a real backend applies it (see
     * PassDraw::program_override_description and FrameRecorder::render): the commands handed over are the shared list
     * the engine collected, never a rewrite.
     */
    void consumeCommands(const std::vector<DrawItem>& commands,
                         const CameraSnapshot& camera,
                         const sptr<const ShaderProgramDescription>& program_override)
    {
        ++render_calls;
        last_camera = camera;
        render_cameras.push_back(camera);
        draw_item_counts.push_back(commands.size());
        last_programs.clear();
        last_programs.reserve(commands.size());
        last_polygon_modes.clear();
        last_polygon_modes.reserve(commands.size());
        last_commands_authored_polygon_modes.clear();
        last_commands_authored_polygon_modes.reserve(commands.size());
        last_point_sizes.clear();
        last_point_sizes.reserve(commands.size());
        last_line_widths.clear();
        last_line_widths.reserve(commands.size());
        for (const auto& command : commands) {
            last_programs.push_back(program_override != nullptr ? program_override : command.programDescription());
            last_commands_authored_polygon_modes.push_back(command.authored_state.polygonMode);
            // The EFFECTIVE mode, resolved the way a real backend does it: what the content authored, weighed
            // against the pass that draws it (the rasterisation override travels with the pass' state, not in the
            // commands - see StateResolution.hpp's resolveRenderState).
            last_polygon_modes.push_back(resolveRenderState(command.authored_state, pass_state, Topology::Triangles).state.polygonMode);
            last_point_sizes.push_back(resolveRenderState(command.authored_state, pass_state, Topology::Triangles).state.pointSize);
            last_line_widths.push_back(resolveRenderState(command.authored_state, pass_state, Topology::Triangles).state.lineWidth);
        }
    }

  public:
    // Closed-loop release recording (removePass/clearPasses -> backend).
    int               target_releases      = 0;
    int               pass_releases        = 0;
    RenderTarget*     last_released_target = nullptr;
    const RenderPass* last_released_pass   = nullptr;

    void releasePass(vn::rptr<const RenderPass> pass) override
    {
        ++pass_releases;
        last_released_pass = pass;
    }

    void releaseRenderTarget(RenderTarget* target) override
    {
        ++target_releases;
        last_released_target = target;
    }
};

TEST(RenderEngineTest, AnEngineBorrowsADriverAndReturnsItWhenTheDeviceChangesOrItDies)
{
    // OWNERSHIP OF THE FRAME DRIVER (see RenderDevice::createFrameDriver): the device owns it, the engine borrows it for
    // as long as it drives that device - and re-announcing the same device must not borrow a second one.
    {
        const vn::sptr<MockBackend> backend = vn::make_shared<MockBackend>();
        auto                                 engine = vn::make_shared<RenderEngine>();
        engine->setDevice(backend);
        EXPECT_EQ(backend->sessions_created, 1) << "attaching a device did not borrow its frame driver";
        EXPECT_EQ(backend->sessions_released, 0);

        engine->setDevice(backend); // idempotent: same device, same driver
        EXPECT_EQ(backend->sessions_created, 1) << "re-announcing the same device borrowed another driver";

        engine->setDevice(nullptr);
        EXPECT_EQ(backend->sessions_released, 1) << "replacing the device did not return its driver";
    }

    const vn::sptr<MockBackend> backend = vn::make_shared<MockBackend>();
    {
        auto engine = vn::make_shared<RenderEngine>();
        engine->setDevice(backend);
        EXPECT_EQ(backend->sessions_created, 1);
    }
    EXPECT_EQ(backend->sessions_released, 1) << "a dying engine kept the driver it borrowed";
}

TEST(RenderEngineTest, ADeviceChangeDetachesTheOldSurfaceAndNeedsAnotherInitialize)
{
    // A device swap is a session teardown: the old device's borrowed surface target is unbound, its transients are
    // released, and the engine needs initialize() against the new device before it can drive a frame. Without that,
    // the new device's frame would present through the old device's target or run while "not attached".
    auto first  = vn::make_shared<MockBackend>();
    auto second = vn::make_shared<MockBackend>();
    auto engine = vn::make_shared<RenderEngine>();
    engine->setDevice(first);

    auto area = engine->createArea(engine);
    area->resize(400, 300, 1.0);
    ASSERT_TRUE(engine->initialize());
    EXPECT_EQ(area->target(), &first->surface_half);
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(first->surface_half.resize_calls, 1);
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);

    engine->setDevice(second);
    EXPECT_EQ(engine->device(), second.get());
    EXPECT_EQ(area->target(), nullptr) << "the old device's target must not stay bound to the area";
    EXPECT_EQ(first->sessions_released, 1) << "the old device got its frame driver back";

    const FrameCallOutcome not_attached = engine->frame();
    EXPECT_FALSE(not_attached.ran());
    EXPECT_EQ(not_attached.reason, EngineNotReadyReason::NotInitialized) << "a device change ends the old attach";

    ASSERT_TRUE(engine->initialize());
    EXPECT_EQ(area->target(), &second->surface_half) << "the new device supplies the window target";
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(first->surface_half.resize_calls, 1) << "the old target is never touched again";
    EXPECT_EQ(second->surface_half.resize_calls, 1) << "the frame head hands the size to the new target";
    EXPECT_EQ(second->surface_half.last_surface_width, 400);
    EXPECT_EQ(second->surface_half.last_surface_height, 300);
    EXPECT_EQ(second->surface_half.present_calls, 1);
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);
}

TEST(RenderEngineTest, TheFrameReportCrossesTheEngineWholeAndAbsentPartsStayAbsent)
{
    // A backend that keeps numbers: the engine hands over exactly ITS report. A backend that keeps none
    // answers with those parts DISENGAGED rather than zeroed, because "no counters" and "a frame that
    // counted nothing" are different answers - which is what the silent half below pins.
    class ReportingBackend : public MockBackend {
      public:
        FrameReport frameReport() const noexcept override
        {
            FrameReport report;
            report.counters.emplace();
            report.counters->passes = 7;
            report.retention.emplace();
            report.retention->device_waits = 3;
            report.progress.emplace();
            report.progress->submitted = 11;
            report.progress->completed = 9;
            report.memory.emplace();
            report.memory->used_bytes = 1024;
            return report;
        }
    };

    // 1. No backend: nothing is measured and nothing can be claimed, so no part is engaged.
    auto        engine = vn::make_shared<RenderEngine>();
    FrameReport report = engine->frameReport();
    EXPECT_FALSE(report.counters.has_value());
    EXPECT_FALSE(report.retention.has_value());
    EXPECT_FALSE(report.progress.has_value());
    EXPECT_FALSE(report.memory.has_value());
    EXPECT_FALSE(engine->capabilities().render_targets);

    // 2. A backend that keeps none: the contract's default, and it SAYS so (disengaged, not zeros).
    const vn::sptr<RenderBackend> silent = vn::make_shared<MockBackend>();
    engine->setDevice(silent);
    report = engine->frameReport();
    EXPECT_FALSE(report.counters.has_value()) << "the default is \"no counters\", not an empty frame";
    EXPECT_FALSE(report.retention.has_value());
    EXPECT_FALSE(report.progress.has_value()) << "the default is \"no clock\", not \"nothing in flight\"";
    EXPECT_FALSE(report.memory.has_value()) << "the default is \"no account\", not zero bytes";

    // 3. A backend that keeps them: the whole report crosses the engine unchanged.
    const vn::sptr<RenderBackend> reporting = vn::make_shared<ReportingBackend>();
    engine->setDevice(reporting);
    report = engine->frameReport();
    ASSERT_TRUE(report.counters.has_value());
    EXPECT_EQ(report.counters->passes, 7U);
    ASSERT_TRUE(report.retention.has_value());
    EXPECT_EQ(report.retention->device_waits, 3U);
    ASSERT_TRUE(report.progress.has_value());
    EXPECT_EQ(report.progress->submitted, 11U);
    EXPECT_EQ(report.progress->completed, 9U);
    EXPECT_EQ(report.progress->inFlight(), 2U) << "in flight is the difference, computed once in the vocabulary";
    ASSERT_TRUE(report.memory.has_value());
    EXPECT_EQ(report.memory->used_bytes, 1024U);

    // 4. Capabilities cross the same way: the engine's answer IS the backend's value, whole.
    EXPECT_TRUE(engine->capabilities().render_targets);
}

/*
 * @brief A capability's features are ONE BIT each, and a feature nobody answered is false.
 *
 * The bit set is the whole point of the shape: a host branches BEFORE it plans a frame (a HUD asking for GPU
times, a menu offering a wireframe mode, a texture pipeline asking about anisotropy), and the answer is one
 * value that travels beside the other capabilities rather than a growing family of booleans. This pins the
 * value's own arithmetic - one bit per feature, no overlap, nothing answered by accident - and that the engine
 * hands the backend's bits over unchanged.
 */
TEST(CapabilitiesTest, OneFeatureIsOneBitAndAnUnansweredFeatureIsFalse)
{
    const Capabilities nothing;
    EXPECT_FALSE(nothing.features.supports(Features::Feature::GpuTimings));
    EXPECT_FALSE(nothing.features.supports(Features::Feature::Wireframe));
    EXPECT_FALSE(nothing.features.supports(Features::Feature::AnisotropicFiltering));
    EXPECT_FALSE(nothing.features.supports(Features::Feature::MemoryUsage));

    Capabilities answered;
    answered.features.bits = Features::bit(Features::Feature::Wireframe);
    EXPECT_TRUE(answered.features.supports(Features::Feature::Wireframe));
    EXPECT_FALSE(answered.features.supports(Features::Feature::GpuTimings)) << "one bit per feature";
    EXPECT_FALSE(answered.features.supports(Features::Feature::AnisotropicFiltering)) << "one bit per feature";
    EXPECT_FALSE(answered.features.supports(Features::Feature::MemoryUsage)) << "one bit per feature";

    EXPECT_NE(Features::bit(Features::Feature::GpuTimings), Features::bit(Features::Feature::Wireframe));
    EXPECT_NE(Features::bit(Features::Feature::Wireframe), Features::bit(Features::Feature::AnisotropicFiltering));
    EXPECT_NE(Features::bit(Features::Feature::AnisotropicFiltering), Features::bit(Features::Feature::MemoryUsage));

    // The engine reports the backend's answer unchanged, feature bits included.
    auto backend                 = vn::make_shared<MockBackend>();
    backend->capability_features = Features::bit(Features::Feature::GpuTimings);
    auto engine                  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    EXPECT_TRUE(engine->capabilities().features.supports(Features::Feature::GpuTimings));
    EXPECT_FALSE(engine->capabilities().features.supports(Features::Feature::Wireframe));
}

/*
 * @brief A limit travels beside the feature bits: "anisotropy exists" and "how much of it" are two answers.
 *
 * A host that shows a quality setting needs both; a backend that answers nothing promises one attachment and no
 * anisotropy, which is the honest floor rather than a claim.
 */
TEST(CapabilitiesTest, TheLimitsAreOneValueAndTheFeaturesAnother)
{
    const Capabilities defaults;
    EXPECT_FLOAT_EQ(defaults.limits.max_anisotropy, 1.0F) << "an unanswered limit promises no anisotropy";
    EXPECT_EQ(defaults.limits.max_color_attachments, 1U) << "and one attachment";
    EXPECT_EQ(defaults.limits.max_target_extent, 1U) << "and a one-pixel extent, the smallest a target can be";
    EXPECT_FALSE(defaults.features.supports(Features::Feature::Wireframe)) << "the two values answer separately";

    auto backend                              = vn::make_shared<MockBackend>();
    backend->capability_features              = Features::bit(Features::Feature::AnisotropicFiltering);
    backend->capability_max_anisotropy        = 16.0F;
    backend->capability_max_color_attachments = 8U;
    auto engine                               = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    const Capabilities caps = engine->capabilities();
    EXPECT_TRUE(caps.features.supports(Features::Feature::AnisotropicFiltering));
    EXPECT_FLOAT_EQ(caps.limits.max_anisotropy, 16.0F);
    EXPECT_EQ(caps.limits.max_color_attachments, 8U);
    // The old spellings read the same values (one fact, one storage).
    EXPECT_TRUE(caps.features.supports(Features::Feature::AnisotropicFiltering));
}

TEST(RenderEngineTest, EveryExecutedPassReachesTheBackendOnceAndADisabledOneDoesNot)
{
    // Every executed pass is ONE entry of the frame's value: the backend is told which pass it is (its identity
    // for retained per-pass GPU state and the marker of "active this frame", see FrameDescription::Pass), and
    // every entry is walked to its end, so nothing a pass carried is dropped on the way. A disabled pass is not
    // executed and therefore has no entry.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    auto scene  = vn::make_shared<Scene>();
    PassDesc a_desc;
    a_desc.camera  = camera;
    a_desc.content = scene;
    PassDesc b_desc;
    b_desc.camera  = camera;
    b_desc.content = scene;
    PassDesc hidden_desc;
    hidden_desc.camera  = camera;
    hidden_desc.content = scene;
    hidden_desc.enabled = false;

    const auto pass_a = vn::test::applyPassForTest(engine, std::move(a_desc), 0);
    const auto pass_b = vn::test::applyPassForTest(engine, std::move(b_desc), 1);
    const auto hidden = vn::test::applyPassForTest(engine, std::move(hidden_desc), 2);

    engine->frame();

    ASSERT_EQ(backend->pass_entries.size(), 2u);
    EXPECT_EQ(backend->pass_entries[0], pass_a.get());
    EXPECT_EQ(backend->pass_entries[1], pass_b.get());
    EXPECT_EQ(backend->entries, 2);
    EXPECT_EQ(backend->entries_closed, backend->entries);

    // Enabling the pass again brings its entry (and drawing) back: one declaration diff, re-stated in place.
    vn::test::updatePassForTest(engine, hidden, [](PassDesc& desc) { desc.enabled = true; });
    engine->frame();
    ASSERT_EQ(backend->pass_entries.size(), 5u);
    EXPECT_EQ(backend->pass_entries[2], pass_a.get());
    EXPECT_EQ(backend->pass_entries[3], pass_b.get());
    EXPECT_EQ(backend->pass_entries[4], hidden.get());
    EXPECT_EQ(backend->entries_closed, backend->entries);
}

TEST(RenderEngineTest, RemovePassReleasesBackendPerPassState)
{
    // The primary closed loop: a removed pass' retained GPU state is released
    // by identity (releasePass), not only through the legacy camera-keyed
    // window-layer call.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    auto pass = vn::test::applyPassForTest(engine, PassDesc{}, 0);
    vn::test::removePassForTest(engine, pass.get());

    EXPECT_EQ(backend->pass_releases, 1);
    EXPECT_EQ(backend->last_released_pass, pass.get());
}

TEST(RenderEngineTest, RemovePassReleasesBackendRenderTarget)
{
    // Closed loop: dropping a pass that owns an off-screen target must tell
    // the backend to free that target's GPU resources before the target dies.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    auto target = vn::make_shared<RenderTarget>();
    PassDesc desc;
    desc.target = Target::explicitTarget(target);
    const auto pass = vn::test::applyPassForTest(engine, std::move(desc), 1);

    vn::test::removePassForTest(engine, pass.get());
    EXPECT_EQ(backend->target_releases, 1);
    EXPECT_EQ(backend->last_released_target, target.get());
}

TEST(RenderEngineTest, RemovePassReleasesBackendStateAndTarget)
{
    // Closed loop: dropping a pass must tell the backend to free the per-pass
    // state it retained (keyed by the pass) AND any off-screen target the pass
    // owns.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    auto camera = vn::make_shared<Camera>();
    auto target = vn::make_shared<RenderTarget>();
    PassDesc desc;
    desc.camera = camera;
    desc.target = Target::explicitTarget(target);
    const auto pass = vn::test::applyPassForTest(engine, std::move(desc), 1);

    vn::test::removePassForTest(engine, pass.get());
    EXPECT_EQ(backend->target_releases, 1);
    EXPECT_EQ(backend->last_released_target, target.get());
    EXPECT_EQ(backend->pass_releases, 1);
    EXPECT_EQ(backend->last_released_pass, pass.get());
}

TEST(RenderEngineTest, ClearPassesReleasesEveryRegisteredPass)
{
    // Clearing the pipeline releases the backend resources of each removed
    // pass exactly once (a pass is registered at most once, so no dedupe is
    // needed).
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    auto cam_a  = vn::make_shared<Camera>();
    PassDesc a_desc;
    a_desc.camera = cam_a;
    const auto pass_a = vn::test::applyPassForTest(engine, std::move(a_desc), 0);

    auto cam_b  = vn::make_shared<Camera>();
    auto target = vn::make_shared<RenderTarget>();
    PassDesc b_desc;
    b_desc.camera = cam_b;
    b_desc.target = Target::explicitTarget(target);
    (void)vn::test::applyPassForTest(engine, std::move(b_desc), 5);

    EXPECT_EQ(engine->passCount(), 2u);
    vn::test::clearPassesForTest(engine);
    EXPECT_EQ(engine->passCount(), 0u);
    EXPECT_EQ(backend->target_releases, 1);
    EXPECT_EQ(backend->last_released_target, target.get());
    EXPECT_EQ(backend->pass_releases, 2);
}

/**
 * @brief The frame plan: what a frame of this pipeline consists of, and whether it is telling the truth.
 *
 * The plan is the answer to a question tests used to assemble by hand out of `passCount()` and pointer
 * comparisons - and, more importantly, the thing a human (or a bug report) reads to see a frame's shape.
 */
TEST(RenderEngineTest, FrameTableDescribesThePassesInTheOrderTheyWillRun)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto camera  = vn::make_shared<Camera>();
    auto target  = vn::make_shared<RenderTarget>();

    PassDesc offscreen_desc;
    offscreen_desc.name          = u8"gbuffer";
    offscreen_desc.camera        = camera;
    offscreen_desc.content       = content;
    offscreen_desc.target        = Target::explicitTarget(target);
    offscreen_desc.viewport      = Viewport{ 10, 20, 30, 40 };
    offscreen_desc.attachments   = AttachmentPolicy::drawOver();
    offscreen_desc.inputs        = { ImageInput::byName(u8"SceneColor") };
    offscreen_desc.output        = Output::nameOnly(u8"GBuffer");

    PassDesc present_desc;
    present_desc.name        = u8"present";
    present_desc.camera      = camera;
    present_desc.content     = content;
    present_desc.attachments = AttachmentPolicy(Color(128, 128, 128, 255).toLinear(), false);
    // The producer of the name @c gbuffer reads. A plan is checked for unknown inputs before it is applied (a name
    // nobody in the plan and no host binding publishes), so the wire has to be complete - what the COMPILE then says
    // about the ORDER (an input produced after its reader) is a different report, and the one this case reads.
    present_desc.output = Output::nameOnly(u8"SceneColor");

    PassDesc hud_desc;
    hud_desc.name    = u8"hud";
    hud_desc.enabled = false;

    // The producer first: a plan is checked for unknown inputs when it is applied, so the row that publishes
    // @c SceneColor has to exist when the row that reads it is stated (the ORDER they run at is a separate question).
    const auto present   = vn::test::applyPassForTest(engine, std::move(present_desc), 0);
    const auto offscreen = vn::test::applyPassForTest(engine, std::move(offscreen_desc), -40);
    const auto hud       = vn::test::applyPassForTest(engine, std::move(hud_desc), 60);
    (void)present;
    (void)hud;

    const FrameTable plan = engine->frameTable();
    ASSERT_EQ(plan.passes.size(), 3u);

    // Every fact the pass holds about itself, in the shape a reader wants it: what it draws into, through what,
    // with which content, clearing what, over which rectangle, reading and producing what.
    EXPECT_EQ(plan.passes[0].pass, offscreen.get());
    EXPECT_EQ(plan.passes[0].order, -40);
    EXPECT_EQ(plan.passes[0].name, u8"gbuffer");
    EXPECT_EQ(plan.passes[0].content, content.get());
    EXPECT_EQ(plan.passes[0].camera, camera.get());
    EXPECT_EQ(plan.passes[0].target, target.get());
    EXPECT_TRUE(plan.passes[0].enabled);
    EXPECT_FALSE(plan.passes[0].clears_color);
    ASSERT_TRUE(plan.passes[0].viewport.has_value());
    EXPECT_EQ(plan.passes[0].viewport->width, 30);
    ASSERT_EQ(plan.passes[0].inputs.size(), 1u);
    EXPECT_EQ(plan.passes[0].inputs[0], u8"name:SceneColor") << "the table spells the declaration, not the resolved address";
    EXPECT_EQ(plan.passes[0].output, u8"GBuffer");
    EXPECT_EQ(plan.passes[0].record_micros, 0u) << "nothing has run yet, and the plan does not pretend otherwise";

    // A pass with no target draws to the WINDOW - said by a null target, exactly as the pass itself says it.
    EXPECT_EQ(plan.passes[1].name, u8"present");
    EXPECT_EQ(plan.passes[1].target, nullptr);
    EXPECT_TRUE(plan.passes[1].clears_color);
    EXPECT_EQ(plan.passes[1].clear_color, Color(128, 128, 128, 255).toLinear()) << "the plan carries the linear colour, not the bytes that produced it";
    EXPECT_FALSE(plan.passes[1].clears_depth);
    EXPECT_FALSE(plan.passes[1].viewport.has_value()) << "no viewport: the whole target";

    // A disabled pass is part of the frame's picture and says it will not run.
    EXPECT_EQ(plan.passes[2].name, u8"hud");
    EXPECT_FALSE(plan.passes[2].enabled);

    // ... and the table a human reads says the same things, one line per pass.
    const std::string text = plan.describe().as_std_str();
    EXPECT_NE(text.find("frame table: 3 pass(es) (1 disabled)"), std::string::npos);
    EXPECT_NE(text.find("name='gbuffer'"), std::string::npos);
    EXPECT_NE(text.find("DISABLED"), std::string::npos);
    EXPECT_NE(text.find("clear=linear(0.216,0.216,0.216,1.000)"), std::string::npos)
        << "no depth in the clear: the pass said so, and the text says which space the colour is in";
    EXPECT_NE(text.find("viewport=[10,20 30x40]"), std::string::npos);
    EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 3) << "one line per pass, plus the header";
}

/**
 * @brief A pass can map its draws into a band of the depth buffer, and the plan says which one.
 *
 * The band is a PASS fact (see DepthRange): it is what makes one pass a semantic layer, and it is deliberately
 * not a StateNode item - two subtrees mapping one framebuffer differently would leave a pixel's depth value
 * with no single meaning. The test pins it to the pass and pins the default to "the whole buffer".
 */
TEST(RenderEngineTest, APassMapsItsDrawsIntoItsOwnDepthBand)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto camera  = vn::make_shared<Camera>();
    auto target  = vn::make_shared<RenderTarget>();

    PassDesc plain_desc;
    plain_desc.name   = u8"geometry";
    plain_desc.camera = camera;
    plain_desc.target = Target::explicitTarget(target);

    PassDesc overlay_desc;
    overlay_desc.name        = u8"annotations";
    overlay_desc.camera      = camera;
    overlay_desc.depth_range = DepthRange{ 0.6F, 1.0F }; // the near half: in front of the geometry

    const auto plain   = vn::test::applyPassForTest(engine, std::move(plain_desc), -10);
    const auto overlay = vn::test::applyPassForTest(engine, std::move(overlay_desc), 10);
    (void)plain;

    const FrameTable plan = engine->frameTable();
    ASSERT_EQ(plan.passes.size(), 2u);
    EXPECT_FALSE(plan.passes[0].depth_range.has_value()) << "nobody stated one: the whole buffer, unchanged";
    ASSERT_TRUE(plan.passes[1].depth_range.has_value());
    EXPECT_FLOAT_EQ(plan.passes[1].depth_range->min, 0.6F);
    EXPECT_FLOAT_EQ(plan.passes[1].depth_range->max, 1.0F);

    // The value type says what it means: {0, 1} is "no remapping", and a band outside the buffer or inverted is
    // a caller bug rather than a value the backend should clamp.
    EXPECT_TRUE(DepthRange{}.isDefault());
    EXPECT_TRUE(DepthRange{}.isValid());
    EXPECT_FALSE((DepthRange{ 0.6F, 1.0F }.isDefault()));
    EXPECT_FALSE((DepthRange{ 0.6F, 0.2F }.isValid())) << "an inverted band is not a range";
    EXPECT_FALSE((DepthRange{ -0.1F, 0.5F }.isValid()));

    // Clearing it puts the pass back on the whole buffer: one declaration diff, re-stated in place.
    vn::test::updatePassForTest(engine, overlay, [](PassDesc& desc) { desc.depth_range.reset(); });
    EXPECT_FALSE(engine->frameTable().passes[1].depth_range.has_value());
}

TEST(RenderEngineTest, TheFrameTableIsWhatTheFrameActuallyRan)
{
    // The plan is not a second opinion about the frame: the passes it lists as running, in the order it lists
    // them, are exactly the passes the backend was opened scopes for. Without this the dump would be a plausible
    // story, which is worse than no dump at all.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    PassDesc early_desc;
    early_desc.name    = u8"gbuffer";
    early_desc.content = scene;
    PassDesc main_desc;
    main_desc.name    = u8"main";
    main_desc.content = scene;
    PassDesc hidden_desc;
    hidden_desc.enabled = false;
    PassDesc late_desc;
    late_desc.name = u8"hud";

    const auto late   = vn::test::applyPassForTest(engine, std::move(late_desc), 60);
    const auto hidden = vn::test::applyPassForTest(engine, std::move(hidden_desc), 40);
    const auto main   = vn::test::applyPassForTest(engine, std::move(main_desc), 0);
    const auto early  = vn::test::applyPassForTest(engine, std::move(early_desc), -40);
    (void)hidden;

    engine->frame();

    std::vector<const RenderPass*> planned;
    for (const PassRow& pass : engine->frameTable().passes) {
        if (pass.enabled) {
            planned.push_back(pass.pass);
        }
    }
    EXPECT_EQ(planned, backend->pass_entries) << "the plan's running passes, in order, are what ran";
    ASSERT_EQ(backend->pass_entries.size(), 3u);
    EXPECT_EQ(backend->pass_entries[0], early.get());
    EXPECT_EQ(backend->pass_entries[1], main.get());
    EXPECT_EQ(backend->pass_entries[2], late.get());
}

TEST(RenderEngineTest, TheFrameTableCarriesWhatEachPassLastCost)
{
    // A plan cannot know the future, so the one number that is about the past says so: how long the LAST frame's
    // work on that pass took. A pass that did not run last frame reports none.
    //
    // WHERE THAT WORK IS: the frame runs from the value the compile built (see RenderEngine::buildFrameValue), so
    // what a pass costs the frame is the pass describing itself plus the frame expanding its view - collecting and
    // culling its content - and NOT the wire announcements that follow (those are the backend's cost). A per-frame
    // update an overlay does in its own object is not here either: it runs before the frame is built (see
    // FrameUpdate), so this number stays "this pass' share of the frame's record" and nothing else.
    //
    // A pass is slow by drawing a lot of content, which is what this pins: a scene big enough that describing and
    // expanding it is measurable, and a pass that did not run at all.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    // A scene, so the pass really has something to describe and collect - and enough of it that the measurement is
    // above the microsecond clock's resolution.
    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    for (int index = 0; index < 2000; ++index) {
        root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr));
    }
    (void)scene->publish();
    PassDesc busy_desc;
    busy_desc.name    = u8"busy";
    busy_desc.camera  = vn::make_shared<Camera>();
    setupLookAtCamera(*busy_desc.camera);
    busy_desc.content = scene;
    PassDesc skipped_desc;
    skipped_desc.name    = u8"skipped";
    skipped_desc.enabled = false;

    vn::test::registerPassForTest(engine, busy_desc);
    vn::test::registerPassForTest(engine, skipped_desc, 10);

    const FrameTable before = engine->frameTable();
    ASSERT_EQ(before.passes.size(), 2u);
    EXPECT_EQ(before.passes[0].record_micros, 0u);

    engine->frame();

    const FrameTable after = engine->frameTable();
    ASSERT_EQ(after.passes.size(), 2u);
    EXPECT_GT(after.passes[0].record_micros, 0u) << "describing and expanding a 2000-node scene is measurable work";
    EXPECT_EQ(after.passes[1].record_micros, 0u) << "a pass that did not run has no cost this frame";
}

TEST(RenderEngineTest, ARecycledPassAddressDoesNotInheritTheRemovedPassesCost)
{
    // THE COST COLUMN JOINS BY IDENTITY, NOT BY ADDRESS (design 2.20). A whole-session plan REMOVES a row before the
    // replacement node is allocated (see PassTable::applyValidatedPlan), so the allocator very often hands the removed
    // node's block to the next node of the same kind - the same shape measured for a replaced light. A join
    // on the address then reports the removed pass' number for a pass that has never run, and every counter reads
    // healthy; the row's own registration ticket is the identity that survives.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    for (int index = 0; index < 2000; ++index) {
        root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr));
    }
    (void)scene->publish();

    PassDesc first;
    first.name    = u8"first";
    first.camera  = vn::make_shared<Camera>();
    setupLookAtCamera(*first.camera);
    first.content = scene;
    Plan only_first;
    only_first.passes.push_back(first);
    ASSERT_TRUE(engine->applyPlan(only_first).applied());
    engine->frame();

    const FrameTable measured = engine->frameTable();
    ASSERT_EQ(measured.passes.size(), 1u);
    ASSERT_GT(measured.passes[0].record_micros, 0u) << "the pass ran, so it has a cost to inherit";
    const RenderPass* const measured_pass = measured.passes[0].pass;

    // THE DANGEROUS CONFIGURATION IS THE ALLOCATOR'S CHOICE: the removed node's block may or may not be handed to its
    // replacement (measured it landing there once; a build whose declaration size falls in another heap
    // bucket may not). The replacement is retried a few times and the case SKIPS where the allocator never picks the
    // removed address - the same precondition shape `VkResidencyTest` / `VkBuiltinProgramTest` use - while every
    // replacement is required to start at 0 either way.
    bool recycled = false;
    for (int round = 0; round < 64 && !recycled; ++round) {
        PassDesc next = first;
        next.name     = String(u8"second_") + String::number(round);
        Plan only_next;
        only_next.passes.push_back(next);
        ASSERT_TRUE(engine->applyPlan(only_next).applied());

        const FrameTable replaced = engine->frameTable();
        ASSERT_EQ(replaced.passes.size(), 1u);
        EXPECT_EQ(replaced.passes[0].record_micros, 0u) << "a pass that has not run cannot inherit the removed pass' cost";
        recycled = replaced.passes[0].pass == measured_pass;
    }
    if (!recycled) {
        GTEST_SKIP() << "this allocator did not hand the removed pass' address back";
    }
}

TEST(RenderEngineTest, PassOrderAnswersWhereARegisteredPassRuns)
{
    // The order lives in the ENGINE (applyPlan places the pass in its pass table), so this is the only way to ask
    // where a pass sits in the frame - and an answer doubles as "this pass is registered at all", which is what
    // RenderArea's presentation table is ordered by and what a handle somebody remembers needs to know.
    auto engine = vn::make_shared<RenderEngine>();
    auto camera = vn::make_shared<Camera>();
    PassDesc desc;
    desc.camera = camera;

    // The pass does not exist until the declaration states it, so "not registered" is asked about a name nobody
    // stated: the engine answers null (see passFor).
    EXPECT_FALSE(engine->passOrder(nullptr).has_value());

    const auto pass = vn::test::applyPassForTest(engine, std::move(desc), 7);
    ASSERT_TRUE(engine->passOrder(pass).has_value());
    EXPECT_EQ(*engine->passOrder(pass), 7);

    // A disabled pass is still in the frame's schedule: it is skipped, not unregistered.
    vn::test::updatePassForTest(engine, pass, [](PassDesc& stated) { stated.enabled = false; });
    EXPECT_EQ(*engine->passOrder(pass), 7);

    vn::test::removePassForTest(engine, pass.get());
    EXPECT_FALSE(engine->passOrder(pass).has_value());
}

TEST(RenderEngineTest, StatingTheSameNameTwiceIsOneRowAndTheLastDeclarationWins)
{
    // A PLAN'S IDENTITY IS THE NAME: stating it twice is one row whose declaration the second statement replaces (the
    // node survives, which is what keeps everything the backend keyed by it). The duplicate-instance rule of the old
    // addPass family has nothing left to refuse - there is no "same object twice", only "same name twice".
    auto engine = vn::make_shared<RenderEngine>();
    auto first  = vn::make_shared<Scene>();
    auto second = vn::make_shared<Scene>();

    PassDesc desc;
    desc.name    = u8"restated";
    desc.content = first;
    const auto registered = vn::test::applyPassForTest(engine, desc, 1);
    ASSERT_NE(registered, nullptr);
    EXPECT_EQ(engine->passCount(), 1u);

    desc.content          = second;
    const auto restated = vn::test::applyPassForTest(engine, std::move(desc), 2);
    ASSERT_EQ(restated.get(), registered.get()) << "the node survives the restatement";
    EXPECT_EQ(engine->passCount(), 1u) << "one name, one row";
    EXPECT_EQ(engine->passOrder(registered), 2) << "the last declaration states the order";
    EXPECT_EQ(engine->contentOf(registered), second.get()) << "and the content";
}

TEST(RenderEngineTest, InitializeAttachesToTheDeviceItsCreatorBroughtUp)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    // A borrowed device is UP (its creator brought it up - RenderDevice::initialize), so the attach asks nothing of
    // the device's lifecycle: it binds to what is there.
    EXPECT_TRUE(engine->initialize());
    EXPECT_FALSE(backend->ok) << "the engine never drives the device's lifecycle: initialize() is its creator's, "
                                 "which is what lets two engines drive one device";
    EXPECT_EQ(engine->device(), backend.get());
}

TEST(RenderEngineTest, ARepeatedInitializeKeepsTheDeviceTargetItWasGiven)
{
    // An engine with no area keeps the device's own window target here; asking again on a second initialize() must not
    // request a second target from the device.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    ASSERT_TRUE(engine->initialize());
    ASSERT_TRUE(engine->initialize());
    EXPECT_EQ(backend->target_creations, 1) << "the target already held is kept across initialize";
    ASSERT_TRUE(engine->frame().ran());
}

TEST(RenderEngineTest, AnAttachToADeviceThatIsNotUpIsRefusedOnce)
{
    auto backend = vn::make_shared<MockBackend>();
    backend->up  = false;
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    const EngineLifecycleOutcome first = engine->initialize();
    EXPECT_TRUE(first.refused()) << "a frame driven through a device that is not up would draw nothing";
    EXPECT_EQ(first.reason, EngineLifecycleRefusal::DeviceNotUp);
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 1u);
    EXPECT_TRUE(engine->initialize().refused()) << "the same condition is one report, not one per call";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 1u);
    const FrameCallOutcome outcome = engine->frame();
    EXPECT_EQ(outcome.status, FrameCallOutcome::Status::NotReady);
    EXPECT_EQ(outcome.reason, EngineNotReadyReason::NotInitialized);
    EXPECT_EQ(backend->frames_executed, 0) << "and nothing runs until the creator brings the device up";
}

TEST(RenderEngineTest, FrameSaysWhetherItRan)
{
    auto engine = vn::make_shared<RenderEngine>();

    // No device: nothing to hand a frame to, and that is a different answer from "ran and drew nothing".
    const FrameCallOutcome no_device = engine->frame();
    EXPECT_EQ(no_device.status, FrameCallOutcome::Status::NotReady);
    EXPECT_EQ(no_device.reason, EngineNotReadyReason::NoDevice);

    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    const FrameCallOutcome not_attached = engine->frame();
    EXPECT_EQ(not_attached.status, FrameCallOutcome::Status::NotReady) << "a frame through an engine that never attached is a frame nobody drove";
    EXPECT_EQ(not_attached.reason, EngineNotReadyReason::NotInitialized);
    EXPECT_EQ(backend->frames_executed, 0);

    ASSERT_TRUE(engine->initialize());
    EXPECT_TRUE(engine->frame().ran()) << "no registered pass still means the frame ran";
    EXPECT_EQ(backend->frames_executed, 1);

    engine->shutdown();
    const FrameCallOutcome detached = engine->frame();
    EXPECT_EQ(detached.status, FrameCallOutcome::Status::NotReady);
    EXPECT_EQ(detached.reason, EngineNotReadyReason::NotInitialized);
    EXPECT_EQ(backend->frames_executed, 1) << "a detached engine drives nothing";
}

TEST(RenderEngineTest, FrameRunsPipeline)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    // An explicit pipeline: a window pass (order 0, null render target)
    // carrying a camera and an explicit content scene, drawing to the
    // backbuffer.
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();
    PassDesc desc;
    desc.camera  = cam;
    desc.content = content;
    (void)vn::test::applyPassForTest(engine, std::move(desc), 0);

    engine->frame();

    EXPECT_EQ(backend->pass_entries.size(), 1u) << "the pass arrived in the frame's value";
    EXPECT_EQ(backend->entries_closed, backend->entries);
    EXPECT_EQ(backend->surface_half.present_calls, 1) << "the engine presents the frame it ran, through the surface";
    EXPECT_GE(backend->clear_calls, 1);
}

TEST(RenderEngineTest, APassAnnouncesItsClearPolicyToTheBackend)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    // A pass that CLEARS announces its colour and its depth flag...
    PassDesc clearing_desc;
    clearing_desc.camera      = cam;
    clearing_desc.content     = content;
    clearing_desc.attachments = AttachmentPolicy(Color(10, 20, 30, 255).toLinear(), false);
    (void)vn::test::applyPassForTest(engine, std::move(clearing_desc), 0);

    // ...and a pass that states the policy which clears NOTHING announces NOTHING, so a backend can tell the two
    // apart and this pass does not overwrite what the first one said. It has to SAY it: a Scene pass whose
    // declaration states no policy at all clears, because that is its kind's default.
    PassDesc loading_desc;
    loading_desc.camera      = cam;
    loading_desc.content     = content;
    loading_desc.attachments = AttachmentPolicy::drawOver();
    (void)vn::test::applyPassForTest(engine, std::move(loading_desc), 1);

    engine->frame();

    EXPECT_EQ(backend->clear_calls, 1);
    const Colorf authored = Color(10, 20, 30, 255).toLinear();
    EXPECT_FLOAT_EQ(backend->last_clear_policy.color.r, authored.r) << "the announced colour is the linear one the host authored, not its bytes";
    EXPECT_FLOAT_EQ(backend->last_clear_policy.color.g, authored.g);
    EXPECT_FLOAT_EQ(backend->last_clear_policy.color.b, authored.b);
    EXPECT_FALSE(backend->last_clear_policy.clear_depth);
}

TEST(RenderEngineTest, APassAnnouncesPerAttachmentOpsToTheBackend)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    // A pass that states ops but no group clear still ANNOUNCES a policy: "keep one, discard another" is a statement
    // the backend must receive, and it is the whole point of per-attachment ops (see AttachmentPolicy::color_ops).
    PassDesc desc;
    desc.camera        = cam;
    desc.content       = content;
    desc.attachments   = AttachmentPolicy::drawOver();
    desc.attachments->color_ops = {
        vn::graphics::AttachmentOps{ vn::graphics::LoadOp::Load, vn::graphics::StoreOp::DontCare }
    };
    (void)vn::test::applyPassForTest(engine, std::move(desc), 0);

    engine->frame();

    ASSERT_EQ(backend->clear_calls, 1) << "per-attachment ops are an announcement even without a group clear";
    ASSERT_EQ(backend->last_clear_policy.color_ops.size(), 1u);
    EXPECT_EQ(backend->last_clear_policy.color_ops[0].load, vn::graphics::LoadOp::Load);
    EXPECT_EQ(backend->last_clear_policy.color_ops[0].store, vn::graphics::StoreOp::DontCare);
}

TEST(RenderEngineTest, APassMayClearDepthAndKeepTheColourItIsDrawnOver)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    // A HUD pass: it KEEPS the colour it is drawn over and owns the depth inside its box. The two halves of a clear are
    // independent dimensions (see AttachmentPolicy), so that declaration reaches the backend as exactly that pair - which is
    // what lets a marker's own arrows occlude each other without ever occluding the scene underneath.
    PassDesc hud_desc;
    hud_desc.camera        = cam;
    hud_desc.content       = content;
    hud_desc.viewport      = Viewport{ 8, 8, 64, 64 };
    hud_desc.attachments   = AttachmentPolicy::depthOnly(); // the picture stays, the box' depth is the pass' own
    (void)vn::test::applyPassForTest(engine, std::move(hud_desc), 0);

    engine->frame();

    ASSERT_EQ(backend->clear_calls, 1) << "a depth-only clear IS a clear: the backend must be told";
    EXPECT_FALSE(backend->last_clear_policy.clear_color) << "the picture underneath stays";
    EXPECT_TRUE(backend->last_clear_policy.clear_depth) << "the depth inside the box is the pass' own";
}

TEST(RenderEngineTest, ABackendThatCannotDrawTargetsIsToldOncePerEpisode)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    auto offscreen = vn::make_shared<RenderTarget>();
    PassDesc desc;
    desc.name   = u8"GBuffer";
    desc.target = Target::explicitTarget(offscreen);
    const auto pass = vn::test::applyPassForTest(engine, std::move(desc), 0);

    // This backend honours targets, so the pipeline means what it says and nothing is reported about it.
    engine->frame();
    const std::size_t quiet           = engine->diagnosticCount();
    const std::size_t reported_before = reported.size();

    // The same pipeline on a backend that cannot draw into a target: the pass is recorded in the window
    // instead of where the pipeline put it (a wrong picture, not a slow one), so the engine says so.
    backend->supports_targets = false;
    engine->frame();
    ASSERT_EQ(engine->diagnosticCount(), quiet + 1);
    ASSERT_EQ(reported.size(), reported_before + 1);
    const RenderDiagnostic& diagnostic = reported[reported_before];
    EXPECT_EQ(diagnostic.severity, DiagnosticSeverity::Warning);
    EXPECT_EQ(diagnostic.category, DiagnosticCategory::TargetBuildFailed);
    EXPECT_NE(diagnostic.message.as_std_str().find("GBuffer"), std::string::npos) << "the report names the pass the host has to fix";

    // ONCE: a host looping on frames cannot fix this by drawing another one, so it is an episode.
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), quiet + 1);

    // The ask stops (the pass is skipped), which re-arms the episode: asking again is a new problem.
    vn::test::updatePassForTest(engine, pass, [](PassDesc& stated) { stated.enabled = false; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), quiet + 1);
    vn::test::updatePassForTest(engine, pass, [](PassDesc& stated) { stated.enabled = true; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), quiet + 2);
}

TEST(RenderEngineTest, AHostReportIsCountedApartFromTheEnginesOwnFindings)
{
    // the route receives the engine's findings, its device's reports AND whatever the layer
    // above injects - and the host's report is not an engine finding. `diagnosticCount()` covers Engine +
    // Device, so a host bug no longer reads as "the engine found something".
    auto engine = vn::make_shared<RenderEngine>();
    ASSERT_EQ(engine->diagnosticCount(), 0u);
    ASSERT_EQ(engine->diagnosticCount(DiagnosticOrigin::Host), 0u);
    ASSERT_TRUE(engine->diagnosticsClean());

    // The host's entry: reported (sink and log), marked Host, and LEFT OUT of the engine's number.
    engine->reportHostProblem(DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest, u8"the host noticed something");
    EXPECT_EQ(engine->diagnosticCount(), 0u) << "a host finding was counted as the engine's";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticOrigin::Host), 1u);
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 0u) << "the per-category count uses the same scope as the total";
    EXPECT_TRUE(engine->diagnosticsClean()) << "the engine itself is still clean";

    // A finding the engine BUILDS carries the Engine origin, and that does move both numbers.
    RenderDiagnostic engine_finding;
    engine_finding.origin   = DiagnosticOrigin::Engine;
    engine_finding.severity = DiagnosticSeverity::Warning;
    engine_finding.category = DiagnosticCategory::ContentSkipped;
    engine_finding.code     = u8"engine.pass.input_not_produced";
    engine_finding.message  = u8"pass 'GBuffer' declares an input nothing produced";
    engine->reportDiagnostic(engine_finding);
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::ContentSkipped), 1u);
    EXPECT_FALSE(engine->diagnosticsClean());

    // The host's number is an ANSWER, not a remainder: it does not move when the engine reports.
    EXPECT_EQ(engine->diagnosticCount(DiagnosticOrigin::Host), 1u);
}

TEST(RenderEngineTest, InitializeWithoutADeviceNamesTheMissingPrecondition)
{
    auto engine = vn::make_shared<RenderEngine>();

    const EngineLifecycleOutcome outcome = engine->initialize();
    EXPECT_TRUE(outcome.refused());
    EXPECT_EQ(outcome.reason, EngineLifecycleRefusal::NoDevice);
    EXPECT_FALSE(outcome);
}

TEST(RenderEngineTest, FrameBeforeInitializeIsNoOp)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    // Not initialized: frame should do nothing.
    engine->frame();
    EXPECT_EQ(backend->surface_half.present_calls, 0);
    EXPECT_TRUE(backend->pass_entries.empty());
}

TEST(RenderEngineTest, EngineStartsEmpty)
{
    // Design C: the engine imposes no pipeline - no content scene, no camera,
    // no registered pass until the caller binds everything explicitly.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    EXPECT_EQ(engine->passCount(), 0u);
}

namespace
{

/**
 * @brief A manipulator that only records which call it received: the router's half of the contract, in isolation.
 */
class RecordingManipulator : public CameraManipulator {
  public:
    explicit RecordingManipulator(Camera* camera)
      : CameraManipulator(camera)
    {}

    void apply() override
    {}

    void onMousePress(const vn::windowing::MouseEvent& event) override
    {
        presses.push_back(event.button);
    }

    void onMouseMove(const vn::windowing::MouseEvent&) override
    {
        ++moves;
    }

    void onMouseRelease(const vn::windowing::MouseEvent&) override
    {
        ++releases;
    }

    void onScroll(const vn::windowing::ScrollEvent& event) override
    {
        scrolls += event.deltaY;
    }

    void onKeyDown(const vn::windowing::KeyEvent&) override
    {
        ++key_downs;
    }

    void onKeyUp(const vn::windowing::KeyEvent&) override
    {
        ++key_ups;
    }

    void onResize(const vn::windowing::ResizeEvent& event) override
    {
        resizes.push_back({ event.width, event.height });
    }

    std::vector<vn::windowing::MouseButton> presses;
    int                                  moves     = 0;
    int                                  releases  = 0;
    double                               scrolls   = 0.0;
    int                                  key_downs = 0;
    int                                  key_ups   = 0;
    std::vector<std::pair<int, int>>     resizes;
};

} // namespace

/*
 * @brief The router is the only place that decides WHICH manipulator call a window event means.
 *
 * A mouse event with no button is a move, one with a button is a press or a release, and a key event is a down or an
 * up: that mapping used to be a branch inside SceneView. It is now the router's whole job, so this case drives every
 * event kind and checks the call that arrives - and that no manipulator (nobody listening yet) is a no-op rather
 * than a crash.
 */
TEST(InputRouterTest, TheRouterTurnsEachWindowEventIntoTheCallTheManipulatorExpects)
{
    auto        camera      = vn::make_shared<Camera>();
    auto        manipulator = vn::make_shared<RecordingManipulator>(camera.get());
    InputRouter router(manipulator.get());

    vn::windowing::MouseEvent move;
    move.button = vn::windowing::MouseButton::None;
    router.pushEvent(move);
    EXPECT_EQ(manipulator->moves, 1) << "no button is a move";

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.pressed = true;
    router.pushEvent(press);
    ASSERT_EQ(manipulator->presses.size(), 1U);
    EXPECT_EQ(manipulator->presses[0], vn::windowing::MouseButton::Left);

    vn::windowing::MouseEvent release;
    release.button  = vn::windowing::MouseButton::Left;
    release.pressed = false;
    router.pushEvent(release);
    EXPECT_EQ(manipulator->releases, 1);

    vn::windowing::ScrollEvent scroll;
    scroll.deltaY = 1.5;
    router.pushEvent(scroll);
    EXPECT_DOUBLE_EQ(manipulator->scrolls, 1.5);

    vn::windowing::KeyEvent down;
    down.pressed = true;
    router.pushEvent(down);
    vn::windowing::KeyEvent up;
    up.pressed = false;
    router.pushEvent(up);
    EXPECT_EQ(manipulator->key_downs, 1);
    EXPECT_EQ(manipulator->key_ups, 1);

    // Nobody listening is a no-op, not a crash: a view that has not created its default manipulator yet.
    router.setManipulator(nullptr);
    router.pushEvent(move);
    router.pushEvent(scroll);
    router.pushEvent(up);
    EXPECT_EQ(manipulator->moves, 1);
    EXPECT_DOUBLE_EQ(manipulator->scrolls, 1.5);
    EXPECT_EQ(manipulator->key_ups, 1);
}

/*
 * @brief The layout participant keeps the ORDER the view has always applied: its own step, then registered ones.
 *
 * The order is the point: the camera's aspect, the manipulator's resize and the chain's targets must be settled
 * before a host step re-anchors something against them. Splitting the state out of SceneView must not turn that
 * sequence into whatever registration order happens to be.
 */
TEST(ResizeParticipantTest, AResizeRunsTheSnapshotItStartedWithAndIgnoresEmptySteps)
{
    ResizeParticipant layout;
    layout.resize(800, 600, 1.0);
    int calls = 0;
    layout.addStep([&layout, &calls](int, int) {
        ++calls;
        layout.clearSteps();
    });
    layout.addStep([&calls](int, int) { ++calls; });

    layout.apply({});
    EXPECT_EQ(calls, 2) << "both steps of the list this event started with ran; the clear takes effect next time";

    layout.apply({});
    EXPECT_EQ(calls, 2) << "the next event sees the cleared list";

    layout.addStep(ResizeParticipant::Step{});
    layout.addStep(ResizeParticipant::StepWithRatio{});
    layout.apply({});
    EXPECT_EQ(calls, 2) << "an empty step is not called as a bad_function_call";
}

/*
 * @brief A step is removable by the token addStep returned, and a stale token names nothing later.
 */
TEST(ResizeParticipantTest, AStepIsRemovedByItsTokenAndLeavesTheOthersInOrder)
{
    ResizeParticipant layout;
    std::vector<int>  order;
    const auto        first  = layout.addStep([&order](int, int) { order.push_back(1); });
    const auto        second = layout.addStep([&order](int, int, double) { order.push_back(2); });
    const auto        third  = layout.addStep([&order](int, int) { order.push_back(3); });
    ASSERT_NE(first, 0u);
    ASSERT_NE(second, 0u);
    ASSERT_NE(third, 0u);
    EXPECT_EQ(layout.addStep(ResizeParticipant::Step{}), 0u);
    EXPECT_EQ(layout.addStep(ResizeParticipant::StepWithRatio{}), 0u);

    EXPECT_TRUE(layout.removeStep(second));
    EXPECT_FALSE(layout.removeStep(second)) << "a token is removed once";
    layout.resize(320, 200, 1.0);
    layout.apply({});
    EXPECT_EQ(order, (std::vector<int>{ 1, 3 }));

    order.clear();
    layout.clearSteps();
    const auto later = layout.addStep([&order](int, int) { order.push_back(4); });
    EXPECT_NE(later, third) << "tokens stay unique across clearSteps so a stale token never removes a later step";
    EXPECT_FALSE(layout.removeStep(third)) << "a stale token is a no-op after clearSteps";
    layout.apply({});
    EXPECT_EQ(order, (std::vector<int>{ 4 }));
}

TEST(ResizeParticipantTest, TheViewsOwnStepRunsBeforeTheRegisteredOnes)
{
    ResizeParticipant layout;
    std::vector<int>  order;
    layout.addStep([&order](int, int) { order.push_back(1); });
    layout.addStep([&order](int, int, double) { order.push_back(2); });

    layout.apply([&order](int, int, double) { order.push_back(0); });
    EXPECT_TRUE(order.empty()) << "nothing runs before a usable size is announced";

    layout.resize(800, 600, 2.0);
    EXPECT_EQ(layout.width(), 800);
    EXPECT_EQ(layout.height(), 600);
    EXPECT_DOUBLE_EQ(layout.pixelRatio(), 2.0);
    EXPECT_TRUE(layout.hasSize());

    layout.apply([&order](int width, int height, double ratio) {
        EXPECT_EQ(width, 800);
        EXPECT_EQ(height, 600);
        EXPECT_DOUBLE_EQ(ratio, 2.0);
        order.push_back(0);
    });
    EXPECT_EQ(order, (std::vector<int>{ 0, 1, 2 })) << "the view's step first, then registration order";

    layout.clearSteps();
    order.clear();
    layout.apply([&order](int, int, double) { order.push_back(0); });
    EXPECT_EQ(order, std::vector<int>{ 0 }) << "cleared steps do not run";

    // A size that is not a size is not an announcement; the recorded one stands.
    layout.resize(0, -4, 3.0);
    EXPECT_EQ(layout.width(), 800);
    EXPECT_EQ(layout.height(), 600);
}

/*
 * @brief The view keeps routing input through the router, including to the default manipulator it creates lazily.
 */
TEST(SceneViewTest, InputIsRoutedThroughTheRouterToTheManipulatorTheViewOwns)
{
    auto camera      = vn::make_shared<Camera>();
    auto view        = vn::make_shared<SceneView>();
    auto manipulator = vn::make_shared<RecordingManipulator>(camera.get());
    view->setManipulator(manipulator);

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.pressed = true;
    view->pushEvent(press);
    ASSERT_EQ(manipulator->presses.size(), 1U) << "the facade forwards through the router";
    EXPECT_EQ(view->inputRouter().manipulator(), manipulator.get()) << "the router reads the view's manipulator";

    // The lazy default manipulator is still created on the first event, as it was before the split.
    auto                   plain = vn::make_shared<SceneView>();
    vn::windowing::MouseEvent move;
    move.button = vn::windowing::MouseButton::None;
    plain->pushEvent(move);
    EXPECT_NE(plain->manipulator(), nullptr);
    EXPECT_EQ(plain->inputRouter().manipulator(), plain->manipulator());
}

TEST(SceneViewTest, OwnsCameraAndContentScene)
{
    // A SceneView owns a camera and a content scene; the engine it borrows
    // stays a pure scheduler (no content, no camera).
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();

    ASSERT_NE(view->camera(), nullptr);
    ASSERT_NE(view->scene().get(), nullptr);

    view->setEngine(engine);
    EXPECT_EQ(view->engine(), engine.get());
    EXPECT_EQ(engine->passCount(), 0u); // no pass auto-registered yet
}

TEST(SceneViewTest, ANullSceneClearsToAnEmptySceneAndCanBeRebound)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);

    const sptr<Scene> original = view->scene();
    ASSERT_NE(original, nullptr);
    ASSERT_TRUE(view->setScene(nullptr).bound());
    ASSERT_NE(view->scene(), nullptr) << "the view's scene is never null; clearing names an empty scene";
    EXPECT_NE(view->scene(), original);
    EXPECT_TRUE(pipeline->draws(view->scene())) << "the chain was rebound to the empty scene";

    auto replacement = vn::make_shared<Scene>();
    ASSERT_TRUE(view->setScene(replacement).bound());
    EXPECT_EQ(view->scene(), replacement);
    EXPECT_TRUE(pipeline->draws(replacement)) << "the chain rebinds from the empty scene to the next one";
}

TEST(SceneViewTest, SurfaceLayoutStepsRunOnResize)
{
    // Creator-managed layout: a registered callback receives the surface size
    // on every resize and updates whatever that code owns (targets /
    // viewports). The view only dispatches; it does not decide layout.
    SceneView view;
    bool      called = false;
    int       got_w  = 0;
    int       got_h  = 0;
    view.addSurfaceResizeHandler([&](int w, int h) {
        called = true;
        got_w  = w;
        got_h  = h;
    });

    view.resize(1600, 900);
    EXPECT_TRUE(called);
    EXPECT_EQ(got_w, 1600);
    EXPECT_EQ(got_h, 900);

    // A second resize re-runs the step with the new size.
    view.resize(1280, 720);
    EXPECT_EQ(got_w, 1280);
    EXPECT_EQ(got_h, 720);

    // Clearing drops the registered steps.
    called = false;
    view.clearSurfaceResizeHandlers();
    view.resize(640, 480);
    EXPECT_FALSE(called);
}

TEST(SceneViewTest, ResizingTellsTheCameraTheShapeOfThePictureItDraws)
{
    // ONE CAMERA, ONE PICTURE SHAPE (see Camera), and the view is the one place that knows the shape: the pane's
    // rectangle is the picture, so the camera is given it here - where the size arrives - rather than at the pass
    // that draws with it (which no longer has a say: the engine reports a mismatch, see
    // RenderEngine::collectPictureShapeMismatches). A camera nobody resized keeps its 1:1.
    SceneView view;
    ASSERT_NE(view.camera(), nullptr);
    EXPECT_DOUBLE_EQ(view.camera()->aspect(), 1.0);

    view.resize(1600, 900);
    EXPECT_DOUBLE_EQ(view.camera()->aspect(), 1600.0 / 900.0);

    // The same view's camera follows every size, and a size nobody can draw (nothing to divide by) is not one.
    view.resize(600, 800);
    EXPECT_DOUBLE_EQ(view.camera()->aspect(), 600.0 / 800.0);
    view.resize(0, 0);
    EXPECT_DOUBLE_EQ(view.camera()->aspect(), 600.0 / 800.0) << "a surface with no extent states no shape";
}

TEST(SceneViewTest, AViewDrawsThePipelineItAdopted)
{
    // A view holds no recipe: a chain IS the recipe (built by BuiltinPipeline::build, which is where the options
    // live) and a view only adopts one (SceneView::setChain). So "this view presents a picture" is that two
    // steps and nothing else - before them there is no pass at all, after them exactly the pass that was built.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    EXPECT_EQ(view->chain(), nullptr);
    EXPECT_EQ(engine->passCount(), 0u);

    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 1u);
    EXPECT_EQ(view->chain(), pipeline.get());
    // The pass IS the window pass: it draws this view's camera to the backbuffer (both were given to the builder).
    ASSERT_NE(pipeline->presentingPass(), nullptr);
    EXPECT_TRUE(drawsToWindow(pipeline->presentingPass(), view->camera()));

    // Adopting the chain it already has is one chain, and nothing is re-registered.
    view->setChain(pipeline);
    EXPECT_EQ(engine->passCount(), 1u);

    // DROPPING a chain built with the view as its OWNER takes the rows its scope owns back: such a chain does not
    // clear them in its destructor, so setChain(nullptr) itself has to.
    view->setChain(nullptr);
    pipeline = nullptr;
    ASSERT_EQ(engine->passCount(), 0u) << "the chain owns its rows and released them with its last handle";

    BuiltinPipelineDesc owned_desc;
    owned_desc.camera  = view->camera();
    owned_desc.content = view->scene();
    auto owned         = BuiltinPipeline::build(engine, owned_desc, view->passScope());
    ASSERT_NE(owned, nullptr);
    view->setChain(owned);
    ASSERT_EQ(engine->passCount(), 1u);

    view->setChain(nullptr);
    EXPECT_EQ(view->chain(), nullptr);
    EXPECT_EQ(engine->passCount(), 0u) << "no pass may keep drawing for a view that adopted no chain";
    owned = nullptr;
}

TEST(SceneViewTest, ReplacingAViewScopedChainWithAnotherScopeTakesTheViewsRowsBack)
{
    // A chain built with the view as its scope files its rows under that scope and does not clear them itself (the
    // view owns the scope so a rebuild can restate it). Replacing it with a chain of ANOTHER scope must still release
    // the view-owned rows: the new chain only replaces its own scope's rows, so without the take-back both chains'
    // passes would stay in the frame and draw beside each other.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    BuiltinPipelineDesc desc;
    desc.camera  = view->camera();
    desc.content = view->scene();

    auto owned = BuiltinPipeline::build(engine, desc, view->passScope());
    ASSERT_NE(owned, nullptr);
    view->setChain(owned);
    ASSERT_EQ(engine->passCount(), 1u);
    ASSERT_NE(engine->passFor(String(u8"main"), view->passScope()), nullptr);

    auto independent = BuiltinPipeline::build(engine, desc); // its own scope
    ASSERT_NE(independent, nullptr);
    EXPECT_EQ(engine->passCount(), 2u) << "the independent chain registers its own row beside the view's";

    view->setChain(independent);
    EXPECT_EQ(engine->passCount(), 1u) << "the view's old scope must not keep drawing beside the chain it adopted";
    EXPECT_EQ(engine->passFor(String(u8"main"), view->passScope()), nullptr) << "no row is left under the view's scope";
    EXPECT_NE(engine->passFor(String(u8"main"), independent->passScope()), nullptr) << "the adopted chain's row is the one left";
}

TEST(SceneViewTest, AChainBuiltForOtherContentIsReportedOnceAndIsANewEpisodeOnceTheWireIsRight)
{
    // "The view has content but the surface stays empty" has no other witness: every pass of the chain is legal, and
    // the engine compiles what it was handed. The view is the only object that holds BOTH halves, so the check lives
    // there (see SceneView::checkChainContent) and follows the episode rule like every other wiring report.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    ASSERT_NE(view->scene(), nullptr) << "a view is born with a scene, so there is something to disagree about";

    auto other = vn::make_shared<Scene>();

    BuiltinPipelineDesc desc;
    desc.camera   = view->camera();
    desc.content  = other;
    auto pipeline = BuiltinPipeline::build(engine, desc, view->passScope());
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->diagnosticCount(), 0u) << "building a chain is not a mistake";

    view->setChain(pipeline);
    EXPECT_EQ(engine->diagnosticCount(), 1u) << "no pass of that chain draws the view's scene";
    ASSERT_FALSE(pipeline->draws(view->scene()));
    ASSERT_TRUE(pipeline->draws(other));

    // A second chain built for yet another scene: the same mistake in the same episode is said once.
    auto      third = vn::make_shared<Scene>();
    BuiltinPipelineDesc second_desc;
    second_desc.camera  = view->camera();
    second_desc.content = third;
    view->setChain(BuiltinPipeline::build(engine, second_desc, view->passScope()));
    EXPECT_EQ(engine->diagnosticCount(), 1u) << "one episode, one message";

    // The view's content catches up with the chain it adopted (setScene rebinds the window pass): the wire is right,
    // so the next break is a NEW episode rather than the same silence.
    ASSERT_TRUE(view->setScene(third).bound());
    ASSERT_TRUE(view->chain()->draws(view->scene()));

    auto      fourth = vn::make_shared<Scene>();
    BuiltinPipelineDesc third_desc;
    third_desc.camera  = view->camera();
    third_desc.content = fourth;
    view->setChain(BuiltinPipeline::build(engine, third_desc, view->passScope()));
    EXPECT_EQ(engine->diagnosticCount(), 2u) << "a break after a good frame is a new problem";
}

TEST(SceneViewTest, AdoptingAPipelineDoesNotStandDownForSomebodyElsesPass)
{ // "Whoever speaks first presents" is gone: a pass carrying this view's camera with a null target used to
    // suppress the view's default window pass, inferred from the engine's pass list (global, order-sensitive, and it
    // dropped the SECOND view sharing a camera). Which pass presents which SURFACE is declared on the surface now
    // (RenderArea) - so a view draws the chain it adopted, and the engine's list is only where passes live.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    PassDesc main_desc;
    main_desc.camera = sptr<Camera>(view->camera());
    (void)vn::test::applyPassForTest(engine, std::move(main_desc), 0);

    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 2u) << "the adopted pipeline registers its passes beside whatever is there";
    EXPECT_TRUE(drawsToWindow(pipeline->presentingPass(), view->camera()));
}

TEST(LightRigTest, StudioIsAmbientPlusKeyAndFill)
{
    const LightRig rig = LightRig::studio();

    ASSERT_EQ(rig.lights().size(), 3u);
    // One ambient fill, two directional lights, and every direction actually points somewhere.
    std::size_t ambient     = 0;
    std::size_t directional = 0;
    for (const LightRig::Entry& entry : rig.lights()) {
        if (entry.directional) {
            ++directional;
            EXPECT_TRUE(entry.hasDirection());
        }
        else {
            ++ambient;
        }
    }
    EXPECT_EQ(ambient, 1u);
    EXPECT_EQ(directional, 2u);
    EXPECT_GE(rig.lights()[1].intensity, rig.lights()[2].intensity); // key brighter than fill
}

TEST(LightRigTest, DirectionalFromViewFollowsTheDirectionItIsGiven)
{
    const LightRig rig = LightRig::directionalFromView(vn::math::Vec3d(0.0, 0.0, 1.0));
    ASSERT_EQ(rig.lights().size(), 1u);
    EXPECT_TRUE(rig.lights()[0].directional);
    EXPECT_DOUBLE_EQ(rig.lights()[0].direction.z, 1.0);

    // A zero direction is a light that would light nothing: the rig falls back to the default view direction.
    const LightRig fallback = LightRig::directionalFromView(vn::math::Vec3d(0.0, 0.0, 0.0));
    ASSERT_EQ(fallback.lights().size(), 1u);
    EXPECT_TRUE(fallback.lights()[0].hasDirection());
}

TEST(LightRigTest, AddToLightsTheSceneAndCreatesFreshLightsEveryTime)
{
    auto scene = vn::make_shared<Scene>();
    ASSERT_FALSE(scene->hasLights());

    LightRig::studio().addTo(*scene);
    EXPECT_EQ(scene->lights().size(), 3u);

    // Appending is appending: a second rig adds another set (that is what re-lighting twice means).
    LightRig::studio().addTo(*scene);
    EXPECT_EQ(scene->lights().size(), 6u);

    // The rig holds descriptions, so the two sets are different Light objects, not the same three shared twice.
    EXPECT_NE(scene->lights()[0].get(), scene->lights()[3].get());

    // Weaving the rig through the scene's own entry point is the same thing.
    scene->clearLights();
    scene->addLighting(LightRig::studio());
    EXPECT_EQ(scene->lights().size(), 3u);

    // ... and setLighting() replaces instead of appending (the explicit "this is now the lighting" spelling).
    scene->setLighting(LightRig::directionalFromView());
    EXPECT_EQ(scene->lights().size(), 1u);
    EXPECT_TRUE(scene->lights()[0]->hasDirection());
}

TEST(LightRigTest, TheOriginalLightApiIsUnchanged)
{
    // The rig is a convenience in front of the same mechanism, not a replacement for it.
    auto scene = vn::make_shared<Scene>();
    auto light = vn::make_shared<Light>();

    scene->addLight(light);
    EXPECT_EQ(scene->lights().size(), 1u);
    scene->addLighting(LightRig::directionalFromView());
    EXPECT_EQ(scene->lights().size(), 2u);
    scene->removeLight(light.get());
    EXPECT_EQ(scene->lights().size(), 1u);
    scene->clearLights();
    EXPECT_FALSE(scene->hasLights());
}

TEST(SceneViewViewportTest, ADefaultBuildIsTheBehaviourBeforeAnyOptions)
{
    // No options at all: forward, no HUD, the whole surface - and exactly one window pass, which is what every
    // existing host and test already relied on (J2). The view holds none of it: it holds a chain, or nothing.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);



    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 1u);
    EXPECT_EQ(pipeline->target(BuiltinPipeline::kGBufferTarget), nullptr) << "forward = it draws no G-buffer";
    EXPECT_EQ(pipeline->shadingMode(), ShadingMode::Lit);
    EXPECT_EQ(vn::obj_cast<AxisGizmo>(pipeline->overlayContent(BuiltinPipeline::kGizmoRole)), nullptr);
    EXPECT_EQ(vn::obj_cast<FpsOverlay>(pipeline->overlayContent(BuiltinPipeline::kStatsRole)), nullptr);
    EXPECT_FALSE(pipeline->isPassEnabled(BuiltinPipeline::kGizmoRole));
    EXPECT_FALSE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole));
    // A full viewport is what "no viewport" already means: the pass is left without one, so the default path is
    // byte-for-byte the chain it was before viewports existed.
    ASSERT_NE(pipeline->presentingPass(), nullptr);
    EXPECT_FALSE(pipeline->presentingPass()->viewport().has_value());
}

TEST(SceneViewViewportTest, TheBuildOptionsDecideWhichOverlayPassesExist)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    // The frame's SHAPE, not a count of it: which passes exist is the question, and the plan answers it by name.
    const auto pass_names = [&engine] {
        std::vector<String> names;
        for (const PassRow& pass : engine->frameTable().passes) {
            names.push_back(pass.name);
        }
        return names;
    };

    BuiltinPipelineDesc both;
    both.gizmo.source_camera = view->camera();
    both.fps.enabled         = true;
    auto pipeline            = buildFor(*view, engine, both);
    ASSERT_NE(pipeline, nullptr);

    // Window pass + the two overlays, and both are visible as soon as they exist.
    EXPECT_EQ(pass_names(), (std::vector<String>{ u8"main", u8"axis_gizmo", u8"fps_overlay" }));
    EXPECT_NE(vn::obj_cast<AxisGizmo>(pipeline->overlayContent(BuiltinPipeline::kGizmoRole)), nullptr);
    EXPECT_NE(vn::obj_cast<FpsOverlay>(pipeline->overlayContent(BuiltinPipeline::kStatsRole)), nullptr);
    EXPECT_TRUE(pipeline->isPassEnabled(BuiltinPipeline::kGizmoRole));
    EXPECT_TRUE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole));

    // Dropping an overlay from the options takes its pass away: the next build is a different chain, and the one
    // it replaced takes its own registrations with it.
    BuiltinPipelineDesc readout_only;
    readout_only.fps.enabled = true;
    pipeline                 = buildFor(*view, engine, readout_only);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(pass_names(), (std::vector<String>{ u8"main", u8"fps_overlay" }));
    EXPECT_EQ(vn::obj_cast<AxisGizmo>(pipeline->overlayContent(BuiltinPipeline::kGizmoRole)), nullptr);
    EXPECT_TRUE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole));

    // ... and one build with no overlays leaves exactly the window pass.
    pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(pass_names(), (std::vector<String>{ u8"main" })) << "one pass, still the window pass, and nothing else left over";
    EXPECT_TRUE(drawsToWindow(pipeline->presentingPass(), view->camera()));
}

TEST(SceneViewViewportTest, OverlayVisibilityIsASwitchThatNeverRebuilds)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    BuiltinPipelineDesc with_readout;
    with_readout.fps.enabled = true;
    auto pipeline            = buildFor(*view, engine, with_readout);
    ASSERT_NE(pipeline, nullptr);

    const sptr<RenderPass> readout = pipeline->passByRole(BuiltinPipeline::kStatsRole);
    ASSERT_NE(readout, nullptr);

    for (int i = 0; i < 10; ++i) {
        EXPECT_TRUE(pipeline->setPassEnabled(BuiltinPipeline::kStatsRole, false).applied());
        EXPECT_FALSE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole));
        EXPECT_FALSE(readout->isEnabled());
        EXPECT_TRUE(pipeline->setPassEnabled(BuiltinPipeline::kStatsRole, true).applied());
        EXPECT_TRUE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole));
        EXPECT_TRUE(readout->isEnabled());
    }

    // Nothing was rebuilt and nothing was re-registered: same handle, same pass count.
    EXPECT_EQ(view->chain(), pipeline.get());
    EXPECT_EQ(engine->passCount(), 2u);
    // The state lives on the pass, so a host toggling through the handle is seen by the chain - as one declaration
    // diff, restated through the chain that owns the row (see E-04).
    {
        PassDesc desc = readout->declaration();
        desc.enabled  = false;
        ASSERT_TRUE(pipeline->restate(desc).applied());
    }
    EXPECT_FALSE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole));

    // A chain that has no readout says so - once - instead of silently doing nothing.
    auto              bare        = buildFor(*view, engine);
    const std::size_t diagnostics = engine->diagnosticCount();
    ASSERT_NE(bare, nullptr);
    EXPECT_FALSE(bare->setPassEnabled(BuiltinPipeline::kStatsRole, true).applied());
    EXPECT_FALSE(bare->setPassEnabled(BuiltinPipeline::kGizmoRole, true).applied());
    EXPECT_EQ(engine->diagnosticCount(), diagnostics + 1u) << "one episode, one report (the second call is quiet)";
    EXPECT_FALSE(bare->isPassEnabled(BuiltinPipeline::kStatsRole));
}

// 关掉的档不会因为一次重建又自己亮起来：重建是从**配方**建的（新 pass 天生 enabled），所以"使用者最后一次
// 说的可见性"要跟着重建重新落上去（见 applyOverlayIntent）。
// 关掉的档记在**那条链**上：一条全新的链天生是亮着的（它按选项建，选项里没有"使用者关过它"这件事）。让它在重建
// 之后仍然关着归**重建的那一方**（谁拆谁建谁负责把运行期选择重新落上去 —— 见 SurfaceWindow::buildViewerPipeline，
// 它重建前读的正是这条活着的链）。
TEST(SceneViewViewportTest, AHiddenOverlayIsHiddenOnTheChainItWasStatedOnAndNowhereElse)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    BuiltinPipelineDesc options;
    options.fps.enabled = true;

    auto pipeline = buildFor(*view, engine, options);
    ASSERT_NE(pipeline, nullptr);
    ASSERT_TRUE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole));

    EXPECT_TRUE(pipeline->setPassEnabled(BuiltinPipeline::kStatsRole, false).applied());
    EXPECT_FALSE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole));
    ASSERT_NE(pipeline->passByRole(BuiltinPipeline::kStatsRole), nullptr);
    EXPECT_FALSE(pipeline->passByRole(BuiltinPipeline::kStatsRole)->isEnabled());

    // 一条新链（同样的选项）是亮着的，而被关掉的那条链原样留着 —— "关过"是它自己的状态。
    auto rebuilt = buildFor(*view, engine, options);
    ASSERT_NE(rebuilt, nullptr);
    EXPECT_TRUE(rebuilt->isPassEnabled(BuiltinPipeline::kStatsRole)) << "重建是按选项建的：链不知道使用者关过什么";
    EXPECT_FALSE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole)) << "被关掉的那条链没有被动过";
    EXPECT_EQ(view->chain(), rebuilt.get());
}

// 补出自己的 show/hide 之后，档从配方里去掉再回来：可见性是**使用者最后说的那一句**，不是"新 pass 天生可见"。
// 加一个档是**选项**（多一条 pass、一次建链），加完之后开关是**零重建**的旗标：两件事各钉一次。
TEST(SceneViewViewportTest, AddingAnOverlayIsABuildOptionAndShowingItIsNot)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    ASSERT_EQ(engine->passCount(), 1u);
    EXPECT_FALSE(pipeline->isPassEnabled(BuiltinPipeline::kStatsRole));

    // 这条链没有读数，所以"要一个"是**另建一条**：多一条 pass，多一次建链。旧的句柄先放掉，这样 pass 表里只有
    // 新的那条链（放掉的那条析构时把自己的 pass 摘掉）。
    pipeline = nullptr;
    BuiltinPipelineDesc with_readout;
    with_readout.fps.enabled = true;
    auto readout             = buildFor(*view, engine, with_readout);
    ASSERT_NE(readout, nullptr);
    EXPECT_EQ(engine->passCount(), 2u);
    EXPECT_TRUE(readout->isPassEnabled(BuiltinPipeline::kStatsRole));

    // 从这里开始又是旗标了：再也不会建链。"还是同一条管线"不能拿地址比（放掉的那条会把内存还回去，下一条可能正好落在
    // 那个地址上 —— 弱身份断言就是这样错的），所以这里拿住句柄比对象。
    EXPECT_TRUE(readout->setPassEnabled(BuiltinPipeline::kStatsRole, false).applied());
    EXPECT_TRUE(readout->setPassEnabled(BuiltinPipeline::kStatsRole, true).applied());
    EXPECT_EQ(view->chain(), readout.get());
    EXPECT_EQ(engine->passCount(), 2u);
}

TEST(SceneViewViewportTest, ThePassLevelPolygonModeOverridesTheContentAndCanBeClearedBack)
{
    // A pass can say "draw everything as edges" (RenderPass::setPolygonModeOverride) - what a view's wireframe mode is.
    // The two things worth pinning: it really reaches the commands the backend sees, and CLEARING it puts the
    // content's own state back in charge (unset is not "force fill").
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    // Content that asked for outlines itself (a StateNode subtree).
    auto root = vn::make_shared<StateNode>();
    root->setPolygonMode(PolygonMode::Line);
    root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -2.0), nullptr, u8"geo"));
    view->scene()->setRoot(root);

    auto backend = vn::make_shared<MockBackend>();
    backend->ok  = true;
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    const sptr<RenderPass> window = pipeline->presentingPass();
    ASSERT_NE(window, nullptr);

    // THE HOST PUBLISHES WHAT THE VIEW OWNS (SceneView::publishContent) before each frame it asks for.
    view->publishContent();

    // No override: the content's own Line reaches the backend (and the default is exactly that).
    engine->frame();
    ASSERT_EQ(backend->last_polygon_modes.size(), 1u);
    EXPECT_EQ(backend->last_polygon_modes[0], PolygonMode::Line);
    EXPECT_FALSE(window->polygonModeOverride().has_value());

    // Override to Fill: the pass wins over the content ("show me surfaces"), no rebuild involved.
    {
        PassDesc desc      = window->declaration();
        desc.state.polygonMode = PolygonMode::Fill;
        ASSERT_TRUE(pipeline->restate(desc).applied());
    }
    ASSERT_EQ(window->polygonModeOverride(), PolygonMode::Fill);
    engine->frame();
    ASSERT_EQ(backend->last_polygon_modes.size(), 1u);
    EXPECT_EQ(backend->last_polygon_modes[0], PolygonMode::Fill);

    // Cleared: back to the content's own Line - not to a forced Fill.
    {
        PassDesc desc     = window->declaration();
        desc.state.polygonMode.reset();
        ASSERT_TRUE(pipeline->restate(desc).applied());
    }
    EXPECT_FALSE(window->polygonModeOverride().has_value());
    engine->frame();
    ASSERT_EQ(backend->last_polygon_modes.size(), 1u);
    EXPECT_EQ(backend->last_polygon_modes[0], PolygonMode::Line);
}

TEST(SceneViewViewportTest, ThePassLevelPointSizeOverridesTheContentAndNeverReachesZero)
{
    // The companion of the polygon-mode override for the "show me this scene as points" view: a point cloud at
    // one pixel cannot be read, so the pass may size it. What is pinned here is the same pair as above - the
    // override really reaches the commands the backend sees, and clearing it puts the content's value back -
    // plus the floor: a non-positive size resolves to one pixel from either side.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    auto root = vn::make_shared<StateNode>();
    root->setPointSize(3.0F);
    root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -2.0), nullptr, u8"points"));
    view->scene()->setRoot(root);

    auto backend = vn::make_shared<MockBackend>();
    backend->ok  = true;
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    const sptr<RenderPass> window = pipeline->presentingPass();
    ASSERT_NE(window, nullptr);

    // THE HOST PUBLISHES WHAT THE VIEW OWNS (SceneView::publishContent) before each frame it asks for.
    view->publishContent();

    // The content's own size reaches the backend, and the default is one pixel.
    engine->frame();
    ASSERT_EQ(backend->last_point_sizes.size(), 1u);
    EXPECT_FLOAT_EQ(backend->last_point_sizes[0], 3.0F);
    EXPECT_FALSE(window->pointSizeOverride().has_value());

    // The pass wins over the content ("show me the points, big"), with no rebuild.
    {
        PassDesc desc     = window->declaration();
        desc.state.pointSize = 6.0F;
        ASSERT_TRUE(pipeline->restate(desc).applied());
    }
    ASSERT_EQ(window->pointSizeOverride(), 6.0F);
    engine->frame();
    ASSERT_EQ(backend->last_point_sizes.size(), 1u);
    EXPECT_FLOAT_EQ(backend->last_point_sizes[0], 6.0F);

    // Cleared: back to the content's 3, not to a forced value.
    {
        PassDesc desc   = window->declaration();
        desc.state.pointSize.reset();
        ASSERT_TRUE(pipeline->restate(desc).applied());
    }
    EXPECT_FALSE(window->pointSizeOverride().has_value());
    engine->frame();
    ASSERT_EQ(backend->last_point_sizes.size(), 1u);
    EXPECT_FLOAT_EQ(backend->last_point_sizes[0], 3.0F);
}

TEST(SceneViewViewportTest, ThePassLevelLineWidthOverridesTheContentAndCanBeClearedBack)
{
    // The CAD case: the content states a width per layer, and the viewer thickens every line it draws. Same
    // shape as the point-size and polygon-mode overrides, because they are the same kind of pass property.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    auto root = vn::make_shared<StateNode>();
    root->setLineWidth(2.0F);
    root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -2.0), nullptr, u8"lines"));
    view->scene()->setRoot(root);

    auto backend = vn::make_shared<MockBackend>();
    backend->ok  = true;
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    const sptr<RenderPass> window = pipeline->presentingPass();
    ASSERT_NE(window, nullptr);

    // THE HOST PUBLISHES WHAT THE VIEW OWNS (SceneView::publishContent) before each frame it asks for.
    view->publishContent();
    engine->frame();
    ASSERT_EQ(backend->last_line_widths.size(), 1u);
    EXPECT_FLOAT_EQ(backend->last_line_widths[0], 2.0F);
    EXPECT_FALSE(window->lineWidthOverride().has_value());

    {
        PassDesc desc   = window->declaration();
        desc.state.lineWidth = 5.0F;
        ASSERT_TRUE(pipeline->restate(desc).applied());
    }
    ASSERT_EQ(window->lineWidthOverride(), 5.0F);
    engine->frame();
    ASSERT_EQ(backend->last_line_widths.size(), 1u);
    EXPECT_FLOAT_EQ(backend->last_line_widths[0], 5.0F);

    {
        PassDesc desc   = window->declaration();
        desc.state.lineWidth.reset();
        ASSERT_TRUE(pipeline->restate(desc).applied());
    }
    EXPECT_FALSE(window->lineWidthOverride().has_value());
    engine->frame();
    ASSERT_EQ(backend->last_line_widths.size(), 1u);
    EXPECT_FLOAT_EQ(backend->last_line_widths[0], 2.0F);
}

TEST(RenderEngineTest, APassAnnouncesItsOwnStateForTheContentItDraws)
{
    // The pass side of the state table travels as ONE announcement (RenderBackend::setPassState): its depth policy
    // and its rasterisation override together. That is what lets a backend resolve each command's final state
    // without asking the pass anything (StateResolution.hpp), and what lets a rasterisation switch cost no command
    // rewrite at all.
    auto engine = vn::make_shared<RenderEngine>();
    auto scene  = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -2.0), nullptr, u8"geo"));
    PassDesc pass_desc;
    pass_desc.camera       = vn::make_shared<Camera>();
    pass_desc.state.depth       = DepthPolicy::TestOnly;
    pass_desc.state.polygonMode = PolygonMode::Line;
    pass_desc.content      = scene;
    const auto pass        = vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());
    (void)scene->publish(); // the host's verb (see Scene::publish)
    engine->frame();

    EXPECT_EQ(backend->pass_state.depth, DepthPolicy::TestOnly);
    ASSERT_TRUE(backend->pass_state.polygonMode.has_value());
    EXPECT_EQ(*backend->pass_state.polygonMode, PolygonMode::Line);

    // ... and the announcement IS the state: `state()` is the value the engine sends, not a second copy.
    EXPECT_EQ(pass->state().depth, backend->pass_state.depth);
    EXPECT_EQ(pass->state().polygonMode, backend->pass_state.polygonMode);
    // The content authored no rasterisation, so the pass' override is what the command resolves to - and the
    // command itself was NOT rewritten to say so (nothing to rewrite: the pass state is what decides).
    ASSERT_EQ(backend->last_polygon_modes.size(), 1u);
    EXPECT_EQ(backend->last_polygon_modes[0], PolygonMode::Line);
    EXPECT_FALSE(backend->last_commands_authored_polygon_modes[0].has_value()) << "the command still says what the CONTENT said (nothing)";
}

TEST(SceneViewViewportTest, WireframeIsAnEdgePassWithTheUnlitColourAndNoRebuild)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);

    // Held for the length of the test: "the same chain" then means the same OBJECT, not the same address.
    const sptr<RenderPass> window = pipeline->presentingPass();
    ASSERT_NE(window, nullptr);
    const std::size_t pass_count = engine->passCount();
    ASSERT_FALSE(window->polygonModeOverride().has_value());

    EXPECT_TRUE(pipeline->setShadingMode(ShadingMode::Wireframe).applied());
    EXPECT_EQ(view->chain(), pipeline.get()) << "换到线框不该重建管线";
    EXPECT_EQ(engine->passCount(), pass_count);
    ASSERT_TRUE(window->polygonModeOverride().has_value());
    EXPECT_EQ(*window->polygonModeOverride(), PolygonMode::Line);
    ASSERT_NE(window->program(), nullptr);
    EXPECT_NE(window->program()->name().find(u8"builtin_forward_unlit"), vn::String::npos)
        << "线框用无光照的表面色（这就是 wireframe 的惯例：看结构，不看明暗）";

    // Back to Lit: BOTH overrides go away (and again with no rebuild).
    EXPECT_TRUE(pipeline->setShadingMode(ShadingMode::Lit).applied());
    EXPECT_EQ(view->chain(), pipeline.get());
    EXPECT_FALSE(window->polygonModeOverride().has_value());
    EXPECT_EQ(window->program(), nullptr);
}

TEST(SceneViewViewportTest, TheShadingModeIsAProgramOverrideNotARebuild)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);

    // Held while the "no rebuild" claims are checked: identity here means the same OBJECT, so the claim cannot
    // pass on a recycled address.
    const sptr<RenderPass> window = pipeline->presentingPass();
    ASSERT_NE(window, nullptr);
    const std::size_t pass_count = engine->passCount();

    // Lit is the content's own program: no override at all (the default path is untouched).
    EXPECT_EQ(pipeline->shadingMode(), ShadingMode::Lit);
    EXPECT_EQ(window->program(), nullptr);

    // The four modes are three overrides plus Lit - and every one of them is a PASS property: same chain, same
    // registered passes, so the switch costs an assignment instead of a build.
    for (const auto mode : { ShadingMode::Flat, ShadingMode::Unlit, ShadingMode::Normals, ShadingMode::Lit }) {
        EXPECT_TRUE(pipeline->setShadingMode(mode).applied());
        EXPECT_EQ(pipeline->shadingMode(), mode);
        EXPECT_EQ(view->chain(), pipeline.get()) << "换着色模式不该重建管线";
        EXPECT_EQ(engine->passCount(), pass_count) << "换着色模式不该动 pass 表";
        const bool lit = mode == ShadingMode::Lit;
        EXPECT_EQ(window->program() == nullptr, lit) << "Lit 用内容自己的程序，其余三种是覆盖";
    }

    // ... and the override is a REAL program (a name the backend diagnostics can name), not an empty placeholder.
    EXPECT_TRUE(pipeline->setShadingMode(ShadingMode::Unlit).applied());
    ASSERT_NE(window->program(), nullptr);
    EXPECT_NE(window->program()->name().find(u8"builtin_forward"), vn::String::npos);

    // Changing the STRUCTURE is what costs a build (so the two costs stay separated). The old handle is released
    // first, because while it is held the replaced chain keeps its own passes registered (its destructor is what
    // unregisters them) and the pass count below would be measuring the wrong thing.
    pipeline = nullptr;
    BuiltinPipelineDesc with_readout;
    with_readout.fps.enabled = true;
    auto rebuilt             = buildFor(*view, engine, with_readout);
    ASSERT_NE(rebuilt, nullptr);
    EXPECT_EQ(engine->passCount(), pass_count + 1) << "结构变了才建链（读数档多出一条 pass）";
    EXPECT_EQ(rebuilt->shadingMode(), ShadingMode::Lit) << "重建是按选项建的：运行期那一档不跟着走";
}

// 延迟链 + 非 Lit 档：模式是**几何阶段**的覆盖，而延迟链的 picture pass 是全屏光照（没有几何可着色）—— 链**拒绝**这
// 一档，并且什么都不改。`B4` 之后没有"按前向建"这条修复路径：请求怎么写的，就建哪条链（`effectivePath` 已删除），
// 所以"四条配方 × 四种模式"里画不出来的那一格是一个**回答**，不是一张悄悄改成别的意思的画面。
TEST(SceneViewViewportTest, ADeferredPictureRefusesANonLitModeAndKeepsItsChain)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    BuiltinPipelineDesc options;
    options.path  = ShadingPath::Deferred;
    auto pipeline = buildFor(*view, engine, options);
    ASSERT_NE(pipeline, nullptr);
    ASSERT_NE(pipeline->target(BuiltinPipeline::kGBufferTarget), nullptr) << "the recipe named the deferred picture";

    const sptr<RenderPass> window = pipeline->presentingPass();
    const std::size_t pass_count = engine->passCount();
    ASSERT_NE(window, nullptr);
    const auto program_before = window->program();
    ASSERT_NE(program_before, nullptr) << "the lighting pass draws through its full-screen program";

    // THE ASK AND THE ANSWER AGREE: the chain can express Lit (the absent override) and nothing else on this picture.
    EXPECT_TRUE(pipeline->canExpress(ShadingMode::Lit));
    EXPECT_FALSE(pipeline->canExpress(ShadingMode::Unlit));

    const ChainOutcome unlit = pipeline->setShadingMode(ShadingMode::Unlit);
    EXPECT_TRUE(unlit.cannotExpress()) << "a full-screen picture has no geometry to shade";
    EXPECT_EQ(pipeline->shadingMode(), ShadingMode::Lit) << "the refusal changed nothing";
    EXPECT_EQ(pipeline->presentingPass(), window) << "same chain, same node";
    EXPECT_EQ(engine->passCount(), pass_count);
    EXPECT_EQ(window->program(), program_before) << "the refused mode did not re-program the pass";

    // AND THE G-BUFFER IS STILL THE PICTURE: the refusal did not swap the recipe for a forward one.
    EXPECT_NE(pipeline->target(BuiltinPipeline::kGBufferTarget), nullptr);
}

TEST(SceneViewViewportTest, TheAreaSizeDrivesAspectAndLayoutSteps)
{
    // One area, one picture: what the host reports is the AREA's size, and everything this view derives comes out of
    // that one number - the layout steps, the camera's shape, the overlays' boxes. There is no second rectangle
    // anywhere (that was the multi-pane half, dropped: a host that wants two pictures brings its own passes and
    // their own sub-viewports).
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    BuiltinPipelineDesc options;
    options.gizmo.source_camera = view->camera();
    options.fps.enabled         = true;
    auto pipeline               = buildFor(*view, engine, options);
    ASSERT_NE(pipeline, nullptr);

    int    layout_w           = 0;
    int    layout_h           = 0;
    int    layout_ratio_calls = 0;
    double layout_ratio       = 0.0;
    view->addSurfaceResizeHandler([&](int w, int h) {
        layout_w = w;
        layout_h = h;
    });
    view->addSurfaceResizeHandler([&](int w, int h, double ratio) {
        layout_w = w;
        layout_h = h;
        ++layout_ratio_calls;
        layout_ratio = ratio;
    });

    const std::size_t pass_count_before = engine->passCount();

    view->resize(1280, 720, 2.0);

    EXPECT_EQ(layout_w, 1280);
    EXPECT_EQ(layout_h, 720);
    EXPECT_EQ(layout_ratio_calls, 1);
    EXPECT_DOUBLE_EQ(layout_ratio, 2.0);
    // The picture's SHAPE is the area's (one camera, one shape - see Camera).
    EXPECT_DOUBLE_EQ(view->camera()->aspect(), 1280.0 / 720.0);

    // The picture IS the area: the window pass keeps no rectangle of its own (what a pass without a viewport already
    // means), so the default path is byte-for-byte the chain it was before viewports existed. A host that wants a
    // sub-rectangle states one on the pass itself, in device pixels (RenderPass::setViewport).
    const sptr<RenderPass> window = pipeline->presentingPass();
    ASSERT_NE(window, nullptr);
    EXPECT_FALSE(window->viewport().has_value());

    // The overlays land inside the AREA (they anchor to the corner of their area, in device pixels).
    ASSERT_NE(vn::obj_cast<FpsOverlay>(pipeline->overlayContent(BuiltinPipeline::kStatsRole)), nullptr);
    const std::optional<Viewport> readout = pipeline->passByRole(BuiltinPipeline::kStatsRole)->viewport();
    ASSERT_TRUE(readout.has_value());
    EXPECT_GT(readout->width, 0);
    EXPECT_LE(readout->x + readout->width, 1280 * 2);
    EXPECT_LE(readout->y + readout->height, 720 * 2);

    // Geometry is not recipe: no rebuild happened, the very same chain is still there and nothing was
    // re-registered (whatever the recipe's pass count is, it did not change).
    EXPECT_EQ(view->chain(), pipeline.get());
    EXPECT_EQ(engine->passCount(), pass_count_before);

    // A second announcement goes through the same one path (and keeps the same chain).
    view->resize(800, 600, 1.0);
    EXPECT_EQ(layout_w, 800);
    EXPECT_EQ(layout_h, 600);
    EXPECT_DOUBLE_EQ(view->camera()->aspect(), 800.0 / 600.0);
    EXPECT_EQ(view->chain(), pipeline.get());
}

TEST(SceneViewViewportTest, TheAreaSizeHasOneOwnerAndTheViewReadsIt)
{
    // One owner for the size of the thing a picture ends up in (S6/S9): while a view presents an area, the AREA's
    // number is the one every consumer derives from, and the host feeding the view its own is not read. A view that
    // presents nothing is on its own and behaves exactly as it always did.
    auto engine  = vn::make_shared<RenderEngine>();
    auto surface = engine->createArea(engine);
    auto view    = vn::make_shared<SceneView>();
    view->setEngine(engine);

    // 1) No area: the host's own announcement is the only size (a view used on its own is a legal configuration).
    view->resize(100, 100, 1.0);
    EXPECT_DOUBLE_EQ(view->camera()->aspect(), 1.0);

    // 2) Presented: the area's number wins (800x400 = 2:1), the view's own 100x100 stops being read.
    ASSERT_NE(buildFor(*view, engine), nullptr);
    surface->resize(800, 400, 1.0);
    ASSERT_TRUE(surface->present(*view));
    EXPECT_DOUBLE_EQ(view->camera()->aspect(), 2.0);
    EXPECT_EQ(view->areaWidth(), 800);
    EXPECT_EQ(view->areaHeight(), 400);
    EXPECT_DOUBLE_EQ(view->surfacePixelRatio(), 1.0);

    // 3) The area changes: the view was fed nothing and follows anyway - the measured form of "no second copy".
    surface->resize(320, 400, 1.0);
    EXPECT_DOUBLE_EQ(view->camera()->aspect(), 0.8);

    // 4) Dismissed: the area hands its last size over to the view, which keeps drawing where it was rather than
    //    jumping back to the number from before it was presented.
    ASSERT_TRUE(surface->dismiss(view));
    EXPECT_EQ(view->areaWidth(), 320);
    EXPECT_EQ(view->areaHeight(), 400);
    surface->resize(1280, 720, 1.0);
    EXPECT_EQ(view->areaWidth(), 320) << "an area no longer feeds a view it does not present";

    // 5) Its own announcement is the size again.
    view->resize(300, 600, 1.0);
    EXPECT_DOUBLE_EQ(view->camera()->aspect(), 0.5);

    // 6) A view presented on an already-sized area is laid out at once - the host feeds nothing (the area remembers,
    //    and present() is what makes the view read it).
    auto later = vn::make_shared<SceneView>();
    later->setEngine(engine);
    ASSERT_NE(buildFor(*later, engine), nullptr);
    int later_w = 0;
    int later_h = 0;
    later->addSurfaceResizeHandler([&](int w, int h) {
        later_w = w;
        later_h = h;
    });
    ASSERT_TRUE(surface->present(*later));
    EXPECT_EQ(later_w, 1280) << "the layout step receives the area's size at the moment the view is presented";
    EXPECT_EQ(later_h, 720);
}

TEST(SceneViewViewportTest, ALayoutStepNeverRunsWhileTheViewIsTornDown)
{
    // The demo's layout step calls back into the RenderControl that embeds this view, and the view is destroyed
    // INSIDE that control's widget-tree teardown - after the control's own Impl is gone. A step that ran from the
    // destructor therefore read a dead widget (the shutdown crash this records).
    // THE CONTRACT: a step runs on a size and when a chain is ADOPTED; dropping one - and dying - runs none.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    view->resize(800, 600, 1.0);

    int calls = 0;
    view->addSurfaceResizeHandler([&calls](int, int) { ++calls; });

    BuiltinPipelineDesc options;
    options.gizmo.source_camera = view->camera();
    ASSERT_NE(buildFor(*view, engine, options), nullptr);
    EXPECT_EQ(calls, 1) << "adopting a chain sizes it at once: that is a geometry event, and a step is due";

    calls = 0;
    view->setChain(nullptr);
    EXPECT_EQ(calls, 0) << "a dropped chain has nothing to size, so no step runs for it";

    // Re-adopt, then let the view die with a chain still adopted: the teardown path the crash took.
    ASSERT_NE(buildFor(*view, engine, options), nullptr);
    calls = 0;
    view.reset();
    EXPECT_EQ(calls, 0) << "destroying the view must not run a creator's layout step";
}

TEST(SceneViewViewportTest, TheOverlayBoxSitsInTheAreaCorner)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    BuiltinPipelineDesc options;
    options.gizmo.source_camera = view->camera();
    auto pipeline               = buildFor(*view, engine, options);
    ASSERT_NE(pipeline, nullptr);
    ASSERT_NE(vn::obj_cast<AxisGizmo>(pipeline->overlayContent(BuiltinPipeline::kGizmoRole)), nullptr);

    view->resize(400, 300, 1.0);

    // The default gizmo still sits in the bottom-left corner of the surface with its 12 px margin: a full
    // viewport must not move anything.
    const std::optional<Viewport> box = pipeline->passByRole(BuiltinPipeline::kGizmoRole)->viewport();
    ASSERT_TRUE(box.has_value());
    EXPECT_EQ(box->x, 12);
    EXPECT_EQ(box->y, 300 - 12 - kAxisGizmoBoxSize);
    EXPECT_EQ(box->width, kAxisGizmoBoxSize);
}

// 应用自己上屏时，视图**不被建链** —— 那条"表里有声明就不建自己的链"的规则归渲染控件（SurfaceWindow::init 先看
// 表），于是这个视图什么也不画。而把**没有链**的视图声明为呈现是**被拒**的（表把声明解析成"视图采纳的那条链的
// pass"，没有链就没有东西可指），拒绝会说出来 —— 不然宿主会以为窗口正在被画。
TEST(SceneViewViewportTest, AnApplicationWindowPassLeavesTheViewWithNothingToDeclare)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    auto surface = engine->createArea(engine);

    // The application presents this surface itself (its own deferred main pass) and DECLARES it.
    PassDesc main_desc;
    main_desc.camera = sptr<Camera>(view->camera());
    const auto main  = vn::test::applyPassForTest(engine, std::move(main_desc), 0);
    ASSERT_TRUE(surface->present(main));
    ASSERT_TRUE(surface->hasPresentation());

    // The view adopted nothing, so nothing was built for it and there is no picture of its own.
    EXPECT_EQ(engine->passCount(), 1u);
    EXPECT_EQ(view->chain(), nullptr);

    const std::size_t diagnostics = engine->diagnosticCount();
    EXPECT_FALSE(surface->present(*view)) << "a declaration has to point at a pass of the pipeline the view adopted";
    EXPECT_GT(engine->diagnosticCount(), diagnostics) << "and it says so instead of silently accepting";
}

/**
 * @brief A view whose engine has been released reports it, instead of dangling or propping the engine up.
 *
 * The view and its chain BORROW the engine through weak handles (`wptr<RenderEngine>`): the passes live in
 * the engine's list, so both must be able to reach it, but neither may keep it alive - an ownership edge from a child
 * to its parent means a "released" engine lives on for as long as anything it served still exists, and the day
 * something drops the last of those it dies under a live borrow.
 *
 * So the behaviour that is pinned here is the pair: dropping the last owner's handle DESTROYS the engine (the borrows
 * answer nothing), and everything that is the view's own - camera, surface size, layout - keeps working, because none
 * of it was ever the engine's.
 */
TEST(SceneViewViewportTest, AViewWhoseEngineWasReleasedReportsIt)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(view->engine(), engine.get());
    EXPECT_EQ(pipeline->isValid(), true);

    // The host drops the last reference to the engine: nothing borrows it strongly, so this is where it dies.
    engine = nullptr;

    EXPECT_EQ(view->engine(), nullptr) << "a borrow must not keep its engine alive, and must not dangle either";
    EXPECT_FALSE(pipeline->isValid()) << "the chain's passes went with the engine that ran them";

    // What the view owns is unaffected: the size is the view's own statement and the camera's shape follows it.
    view->resize(800, 600, 1.0);
    EXPECT_DOUBLE_EQ(view->camera()->aspect(), 800.0 / 600.0);
    EXPECT_EQ(view->areaWidth(), 800);
    EXPECT_EQ(pipeline->presentingPass(), nullptr) << "the node it presented with went with the engine's table (a chain holds no pass of its own)";
}

TEST(SceneViewTest, DefaultManipulatorBindsViewCameraAndScene)
{
    auto view = vn::make_shared<SceneView>();

    // The default orbit manipulator is created lazily on first access and is
    // bound to the view's camera.
    CameraManipulator* manip = view->manipulator();
    ASSERT_NE(manip, nullptr);
    EXPECT_EQ(manip->camera(), view->camera());
    EXPECT_EQ(view->manipulator(), manip); // cached

    // A custom manipulator replaces the default.
    auto cam    = vn::make_shared<Camera>();
    auto custom = vn::make_shared<OrbitCameraManipulator>(cam.get());
    view->setManipulator(custom);
    EXPECT_EQ(view->manipulator(), custom.get());
}

TEST(SceneViewTest, AManipulatorReceivesTheViewsSceneThroughTheBaseHook)
{
    struct SceneRecorder : OrbitCameraManipulator {
        explicit SceneRecorder(Camera* camera)
          : OrbitCameraManipulator(camera)
        {}

        void setScene(vn::rptr<Scene> scene) override
        {
            seen.push_back(scene);
            OrbitCameraManipulator::setScene(scene);
        }

        std::vector<vn::rptr<Scene>> seen;
    };

    auto view   = vn::make_shared<SceneView>();
    auto custom = vn::make_shared<SceneRecorder>(view->camera().get());
    view->setManipulator(custom);
    ASSERT_FALSE(custom->seen.empty()) << "attaching a manipulator hands it the view's current scene";
    EXPECT_EQ(custom->seen.back(), view->scene().get());

    auto replacement = vn::make_shared<Scene>();
    ASSERT_TRUE(view->setScene(replacement).bound());
    EXPECT_EQ(custom->seen.back(), replacement.get()) << "a scene change reaches a host's subclass through the base hook";
}

TEST(SceneViewTest, SetSceneReachesDefaultWindowPassAndSceneAwareManipulator)
{
    // Replacing the view's scene must reach BOTH consumers the view created:
    // the adopted chain's window pass (whose content is bound to the PASS, not to the
    // view) and a scene-aware manipulator, which holds a NON-OWNING scene
    // pointer and would otherwise navigate a scene the host may have dropped
    // (a use-after-free once its last reference goes away).
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    auto view = vn::make_shared<SceneView>();
    view->setEngine(engine);

    // Both scenes get a root: collectDrawItems() only counts a walk when
    // there is something to walk, so the count below is the observable.
    auto original = view->scene();
    original->setRoot(vn::make_shared<Group>());

    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);
    ASSERT_EQ(engine->passCount(), 1u);
    auto* orbit = dynamic_cast<OrbitCameraManipulator*>(view->manipulator());
    ASSERT_NE(orbit, nullptr);
    EXPECT_EQ(orbit->scene(), original.get());

    auto replacement = vn::make_shared<Scene>();
    replacement->setRoot(vn::make_shared<Group>());
    const auto original_walks = engine->contentCollectCount();

    ASSERT_TRUE(view->setScene(replacement).bound());
    EXPECT_EQ(view->scene().get(), replacement.get());
    EXPECT_EQ(orbit->scene(), replacement.get());

    // One frame: the chain's window pass must now walk the REPLACEMENT scene
    // (its bound content) and no longer the scene it replaced.
    ASSERT_TRUE(engine->initialize());
    (void)replacement->publish(); // the host's verb (see Scene::publish)
    engine->frame();
    EXPECT_EQ(engine->contentCollectCount() - original_walks, 1u) << "the replacement scene's view was walked once";
    EXPECT_EQ(replacement->contentCollectCount(), 0u) << "the content's own collect is not called by a frame any more";
    EXPECT_EQ(original->contentCollectCount(), 0u);
}

TEST(SceneViewTest, ARefusedSceneRebindKeepsTheViewAndItsChainOnTheSameScene)
{
    // THE VIEW AND ITS CHAIN NAME ONE SCENE (`G1`): when the chain refuses the re-bind, the view must keep the
    // scene the chain still draws, and the reason must travel with the answer. The old order committed `scene_`
    // first, so a refused rebind left `scene()` and `chain()->draws(scene())` disagreeing - and the diagnostic's
    // own remedy ("set the scene between frames") was a no-op, because the same pointer early-returned.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);

    auto original = view->scene();
    original->setRoot(vn::make_shared<Group>());

    auto replacement = vn::make_shared<Scene>();
    replacement->setRoot(vn::make_shared<Group>());
    ASSERT_TRUE(view->setScene(replacement).bound());
    ASSERT_NE(buildFor(*view, engine), nullptr);

    // A ROW THE PLAN CANNOT STATE: a transient target with no identity is the one defect a closed `Target` can still
    // state (see its note), so every commit of this chain's shape is refused until it is repaired - the "not Busy"
    // half of a refused rebind.
    const PassDesc valid = view->chain()->presentingPass()->declaration();
    PassDesc       broken = valid;
    broken.name            = u8"broken_row";
    broken.target          = Target::transient(String()); // a transient identity is what the table is keyed by
    ASSERT_TRUE(view->chain()->addPass(broken));
    ASSERT_TRUE(view->chain()->apply().invalid());

    auto third = vn::make_shared<Scene>();
    third->setRoot(vn::make_shared<Group>());

    const SceneBindOutcome refused = view->setScene(third);
    EXPECT_FALSE(refused.bound());
    EXPECT_TRUE(refused.chain.invalid()) << "the chain's answer is the reason, not a bare false";
    EXPECT_EQ(view->scene().get(), replacement.get()) << "the view did not name a scene its chain does not draw";
    EXPECT_TRUE(view->chain()->draws(view->scene()));

    // REPAIR AND RETRY WITH THE SAME SCENE: the view still names `replacement`, so the retry is a real one - the
    // same pointer early-returned under the old order, which is the defect this case pins.
    PassDesc fixed = valid;
    fixed.name     = u8"broken_row";
    ASSERT_TRUE(view->chain()->addPass(fixed));
    ASSERT_TRUE(view->chain()->apply().applied());

    EXPECT_TRUE(view->setScene(third).bound()) << "the retry with the same scene reaches the chain";
    EXPECT_EQ(view->scene().get(), third.get());
    EXPECT_TRUE(view->chain()->draws(third));
}

TEST(RenderEngineTest, DefaultContentProgramForwardedToBackend)
{
    // The program program-less content is shaded with is held by the engine and forwarded to the
    // backend. There is no shading-model lookup: the engine's default is the NAMED forward program
    // (chosen once in the constructor), and whatever the host sets is what the backend is told —
    // both at initialize() and immediately on a running session, so the engine's accessor and the
    // picture cannot disagree.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    ASSERT_NE(engine->defaultContentProgram(), nullptr);
    EXPECT_NE(engine->defaultContentProgram(), nullptr);

    const auto flat = vn::graphics::flatForwardProgram();
    engine->setDefaultContentProgram(flat);
    EXPECT_EQ(engine->defaultContentProgram(), flat);

    engine->setDevice(backend);
    EXPECT_TRUE(engine->initialize());
    EXPECT_EQ(backend->default_content_program_sets, 1);
    EXPECT_EQ(backend->last_default_content_program, flat);

    // A running session is told too (the backend rebuilds its shading side), and "none" is a legal
    // answer: content without its own program is then reported and skipped, not shaded with a guess.
    engine->setDefaultContentProgram(nullptr);
    EXPECT_EQ(backend->default_content_program_sets, 2);
    EXPECT_EQ(backend->last_default_content_program, nullptr);
    EXPECT_EQ(engine->defaultContentProgram(), nullptr);
}

TEST(RenderEngineTest, RegisteredPassesRunInAscendingOrder)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    // Passes are explicit: one content scene bound to three registered scene
    // passes (pre order<0, window pass order 0, post order>0).
    auto content    = vn::make_shared<Scene>();
    auto window_cam = vn::make_shared<Camera>();
    window_cam->setName(u8"window");
    auto pre_cam = vn::make_shared<Camera>();
    pre_cam->setName(u8"shadow/pre");
    auto post_cam = vn::make_shared<Camera>();
    post_cam->setName(u8"postfx");

    PassDesc main_desc;
    main_desc.camera  = window_cam;
    main_desc.content = content;
    PassDesc pre_desc;
    pre_desc.camera  = pre_cam;
    pre_desc.content = content;
    PassDesc post_desc;
    post_desc.camera  = post_cam;
    post_desc.content = content;

    (void)vn::test::applyPassForTest(engine, std::move(main_desc), 0); // window-present pass.
    (void)vn::test::applyPassForTest(engine, std::move(pre_desc), -5); // shadow-map style pass before the window pass.
    const auto post = vn::test::applyPassForTest(engine, std::move(post_desc), 5); // post-processing pass after the window pass.
    EXPECT_EQ(engine->passCount(), 3u);

    // THE HOST PUBLISHES (see Scene::publish): a frame draws the publication that stood when it was built.
    (void)content->publish();

    const int before = backend->render_calls;
    engine->frame();
    // pre + main + post = three render calls per frame.
    EXPECT_EQ(backend->render_calls - before, 3);
    // The last rendered pass is the highest-order (post) pass: its own VIEW, which is what a frame carries now.
    EXPECT_TRUE(backend->last_camera.present);
    EXPECT_TRUE(backend->last_camera.view.isEqual(post->camera()->viewMatrix(), 1e-12)) << "the postfx pass' own camera";

    vn::test::removePassForTest(engine, post.get());
    EXPECT_EQ(engine->passCount(), 2u);
    const int before2 = backend->render_calls;
    engine->frame();
    // Only pre + main now.
    EXPECT_EQ(backend->render_calls - before2, 2);

    vn::test::clearPassesForTest(engine);
    EXPECT_EQ(engine->passCount(), 0u);
}

TEST(RenderEngineTest, PassContentLivesInThePassDeclaration)
{
    // Content is one field of the pass' declaration (PassDesc::content): addPass states it, bindPassContent rewrites
    // it, and the engine keeps no second copy. An unregistered pass is refused rather than silently "bound".
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto sceneA = vn::make_shared<Scene>();
    auto sceneB = vn::make_shared<Scene>();
    auto cam    = vn::make_shared<Camera>();
    cam->setName(u8"pass-view");

    // Explicit content: pass A draws sceneA; pass B has no content.
    PassDesc a_desc;
    a_desc.camera  = cam;
    a_desc.content = sceneA;
    const auto passA = vn::test::applyPassForTest(engine, std::move(a_desc), 5);
    PassDesc b_desc;
    b_desc.camera = cam;
    const auto passB = vn::test::applyPassForTest(engine, std::move(b_desc), -5);

    EXPECT_EQ(engine->passCount(), 2u);
    EXPECT_EQ(engine->contentOf(passA), sceneA.get());
    EXPECT_EQ(engine->contentOf(passB), nullptr);
    // Unknown passes have no content.
    EXPECT_EQ(engine->contentOf(nullptr), nullptr);

    // Runtime rebind of the registered pass.
    EXPECT_TRUE(engine->bindPassContent(passA, sceneB).bound());
    EXPECT_EQ(engine->contentOf(passA), sceneB.get());

    // Bind the previously content-less pass.
    auto sceneC = vn::make_shared<Scene>();
    EXPECT_TRUE(engine->bindPassContent(passB, sceneC).bound());
    EXPECT_EQ(engine->contentOf(passB), sceneC.get());
    EXPECT_EQ(engine->contentOf(passA), sceneB.get());

    // Clearing a binding leaves the pass content-less (draws nothing).
    EXPECT_TRUE(engine->bindPassContent(passB, nullptr).bound());
    EXPECT_EQ(engine->contentOf(passB), nullptr);
    EXPECT_EQ(engine->contentOf(passA), sceneB.get());

    // A pass the engine does not know is a binding that did not happen, and it says so.
    auto unregistered = vn::make_shared<RenderPass>();
    EXPECT_TRUE(engine->bindPassContent(unregistered, sceneC).notRegistered());
    EXPECT_TRUE(engine->bindPassContent(nullptr, sceneC).notRegistered());
    EXPECT_EQ(unregistered->content(), nullptr) << "a refused bind must not edit the pass either";

    // The registry handle is the same call, so it answers the same thing.
    EXPECT_TRUE(engine->passes(engine).bindPassContent(passB, sceneC).bound());
    EXPECT_TRUE(engine->passes(engine).bindPassContent(unregistered, sceneC).notRegistered());
}

TEST(RenderPassTest, NamedOutputAndInputSlots)
{
    // The declaration IS the value: a name that is empty publishes nothing, and an empty input name declares
    // nothing (ImageInput::byName("") answers Kind::None), so an entry either names a published output or is a
    // hole that keeps its position in the list - never a second spelling of an object.
    PassDesc desc;
    desc.output = Output::nameOnly(u8"SceneColor");
    desc.inputs = { ImageInput::byName(u8"ShadowMap"), ImageInput::byName(u8"SceneColor"), ImageInput::byName(u8"") };
    RenderPass pass;
    vn::graphics::detail::PassNode::adopt(pass, std::move(desc));

    EXPECT_EQ(pass.outputName(), u8"SceneColor");
    ASSERT_EQ(pass.inputs().size(), 3u);
    EXPECT_EQ(pass.inputs()[0].kind(), ImageInput::Kind::Name);
    EXPECT_EQ(pass.inputs()[0].name(), u8"ShadowMap");
    EXPECT_EQ(pass.inputs()[1].name(), u8"SceneColor");
    EXPECT_EQ(pass.inputs()[2].kind(), ImageInput::Kind::None) << "an empty name declares nothing";
    EXPECT_EQ(pass.inputs()[0].description(), u8"name:ShadowMap");
    EXPECT_EQ(pass.inputs()[2].description(), u8"(empty)");

    PassDesc cleared = pass.declaration();
    cleared.inputs.clear();
    vn::graphics::detail::PassNode::adopt(pass, std::move(cleared));
    EXPECT_TRUE(pass.inputs().empty());
}

TEST(RenderPassTest, ViewportObjectDefaultsAndRoundTrip)
{
    // A pass holds a Viewport object; unset = full surface (default).
    PassDesc desc;
    desc.viewport = Viewport{ 4, 5, 96, 96 };
    RenderPass pass;
    vn::graphics::detail::PassNode::adopt(pass, std::move(desc));
    ASSERT_TRUE(pass.viewport().has_value());
    const Viewport vp = *pass.viewport();
    EXPECT_EQ(vp.x, 4);
    EXPECT_EQ(vp.y, 5);
    EXPECT_EQ(vp.width, 96);
    EXPECT_EQ(vp.height, 96);
    EXPECT_TRUE(vp.isValid());

    PassDesc cleared = pass.declaration();
    cleared.viewport.reset();
    vn::graphics::detail::PassNode::adopt(pass, std::move(cleared));
    EXPECT_FALSE(pass.viewport().has_value());
    EXPECT_FALSE(pass.depthView().has_value()) << "an unstated depth view is absence, not a default DepthView";
}

TEST(RenderEngineTest, ResizeDoesNotManagePassLayout)
{
    // The engine only rebuilds its own swapchain on a surface resize; it does
    // not touch target sizes or pass viewports - their creators maintain them
    // (e.g. via SceneView layout steps).
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(320, 180);
    auto cam  = vn::make_shared<Camera>();
    PassDesc desc;
    desc.camera   = cam;
    desc.target   = Target::explicitTarget(target);
    desc.viewport = Viewport{ 10, 20, 100, 50 };
    const auto pass = vn::test::applyPassForTest(engine, std::move(desc), 5);

    // The size the passes lay themselves out on is the AREA's announcement (see RenderArea).
    auto area = engine->createArea(engine);
    area->resize(1600, 900);

    // The pass's viewport and the target size are untouched by the engine.
    EXPECT_EQ(target->width(), 320);
    EXPECT_EQ(target->height(), 180);
    ASSERT_TRUE(pass->viewport().has_value());
    const Viewport vp = *pass->viewport();
    EXPECT_EQ(vp.x, 10);
    EXPECT_EQ(vp.y, 20);
    EXPECT_EQ(vp.width, 100);
    EXPECT_EQ(vp.height, 50);
}

TEST(RenderEngineTest, NamedOutputRegistryPublishResolve)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto rt = vn::make_shared<RenderTarget>();
    EXPECT_EQ(engine->resolve(u8"SceneColor"), nullptr);

    engine->publish(u8"SceneColor", rt);
    EXPECT_EQ(engine->resolve(u8"SceneColor"), rt.get());

    // Publishing under the same name replaces the entry.
    auto rt2 = vn::make_shared<RenderTarget>();
    engine->publish(u8"SceneColor", rt2);
    EXPECT_EQ(engine->resolve(u8"SceneColor"), rt2.get());

    engine->unpublish(u8"SceneColor");
    EXPECT_EQ(engine->resolve(u8"SceneColor"), nullptr);
}

TEST(RenderEngineTest, OffscreenPassPublishesThenFullscreenPassSamples)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    // An explicit producer pass: it renders into the off-screen target it
    // publishes as "SceneColor" (its content is null here; publishing only
    // needs the non-null target).
    auto cam = vn::make_shared<Camera>();

    // Producer: an off-full-screen pass rendering into a target it publishes as
    // "SceneColor" before the window pass.
    auto rt = vn::make_shared<RenderTarget>();
    rt->setSize(640, 360);
    rt->attachColor(RenderTarget::ColorFormat::RGBA8);
    rt->attachDepth(RenderTarget::DepthFormat::D24);

    PassDesc off_desc;
    off_desc.camera      = cam;
    off_desc.target      = Target::explicitTarget(rt);
    off_desc.output      = Output::nameOnly(u8"SceneColor");
    (void)vn::test::applyPassForTest(engine, std::move(off_desc), -2);

    // Consumer: a FullscreenPass declaring it wants the published "SceneColor", and NAMING the program it
    // draws it with — a full-screen pass has no implicit shading (see FullscreenPass).
    auto copy_program = vn::graphics::fullscreenCopyProgram();
    PassDesc screen_desc;
    screen_desc.kind        = DrawKind::Fullscreen;
    screen_desc.camera      = cam;
    screen_desc.program     = copy_program;
    screen_desc.inputs      = { ImageInput::byName(u8"SceneColor") };
    const auto screen       = vn::test::applyPassForTest(engine, std::move(screen_desc), 100);
    // A full-screen pass composites over existing content, so it never clears.
    EXPECT_FALSE(screen->isClearEnabled());

    const int before = backend->program_draws;
    engine->frame();

    // The FullscreenPass resolved "SceneColor" to the off-screen target and asked
    // the backend to composite it exactly once this frame, through its program.
    EXPECT_EQ(backend->program_draws - before, 1);
    EXPECT_EQ(backend->last_program_source, rt.get());
    EXPECT_EQ(backend->last_program, copy_program->description());
    EXPECT_EQ(screen->sourceTarget(), rt.get());
    // The registry holds the off-screen target after the producer ran.
    EXPECT_EQ(engine->resolve(u8"SceneColor"), rt.get());

    // A PRODUCER THAT DID NOT RUN THIS FRAME leaves nothing to resolve, so the FullscreenPass draws nothing. (A producer
    // the plan does not state at all is a different answer: the plan refuses an input no one publishes - see
    // PlanTest::AnUnknownInputIsRefusedWithItsCodeUnlessTheHostServesIt.)
    auto engine2  = vn::make_shared<RenderEngine>();
    auto backend2 = vn::make_shared<MockBackend>();
    engine2->setDevice(backend2);
    engine2->initialize();
    PassDesc idle_desc;
    idle_desc.name        = u8"idle_producer";
    idle_desc.output      = Output::nameOnly(u8"SceneColor");
    idle_desc.enabled     = false;
    (void)vn::test::applyPassForTest(engine2, std::move(idle_desc), -2);
    PassDesc orphan_desc;
    orphan_desc.kind        = DrawKind::Fullscreen;
    orphan_desc.camera      = cam;
    orphan_desc.program     = vn::graphics::fullscreenCopyProgram();
    orphan_desc.inputs      = { ImageInput::byName(u8"SceneColor") };
    const auto orphan       = vn::test::applyPassForTest(engine2, std::move(orphan_desc), 100);
    engine2->frame();
    EXPECT_EQ(backend2->program_draws, 0);
    EXPECT_EQ(orphan->sourceTarget(), nullptr);

    // A FullscreenPass with NO program is the other half of the same rule: it draws nothing, and the
    // engine says so (once) instead of a backend picking a shading for it.
    auto engine3  = vn::make_shared<RenderEngine>();
    auto backend3 = vn::make_shared<MockBackend>();
    engine3->setDevice(backend3);
    engine3->initialize();
    PassDesc program_less_desc;
    program_less_desc.kind   = DrawKind::Fullscreen;
    program_less_desc.camera = cam;
    program_less_desc.inputs = { ImageInput::byName(u8"SceneColor") };
    engine3->publish(u8"SceneColor", rt);
    const auto program_less = vn::test::applyPassForTest(engine3, std::move(program_less_desc), 100);
    EXPECT_EQ(engine3->diagnosticCount(), 0u);
    engine3->frame();
    EXPECT_EQ(backend3->program_draws, 0);
    EXPECT_EQ(engine3->diagnosticCount(), 1u);
    EXPECT_EQ(program_less->sourceTarget(), rt.get()); // it resolved the source, and still drew nothing
}

// ============ The pass description value ============

// S1 的判据：一条 pass **描述出来的值**与它真的发到线上的那串调用逐项相等。两边读同一份记录型后端 —— 一边是
// 引擎今天走的 execute()（线），一边把它描述的 PassDraw（值）；描述里少填一项、或走错一条调用，这条就红。
TEST(PassDrawTest, WhatAScenePassDescribesIsWhatItAnnounces)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    // 内容：一颗三角形 + 一组非空的灯（灯非空才有意义：空列表也会被公告一次）
    auto scene = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"tri"));
    scene->addLighting(LightRig::studio());

    auto cam = vn::make_shared<Camera>();
    setupLookAtCamera(*cam);

    auto target = vn::make_shared<RenderTarget>();
    target->setSize(64, 36);
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);

    auto pass_desc = [&] {
        PassDesc desc;
        desc.camera           = cam;
        desc.target           = Target::explicitTarget(target);
        desc.viewport         = Viewport{ 4, 2, 32, 18 };
        desc.attachments      = AttachmentPolicy(vn::Color(10, 20, 30).toLinear(), false);
        desc.state.depth      = DepthPolicy::TestOnly;
        desc.state.polygonMode = PolygonMode::Line;
        desc.program = vn::graphics::unlitForwardProgram(); // 走"改写命令"那条路
        return desc;
    }();
    // 这一格的形状写在 CAMERA 上（一个相机一张形状）：pass 的矩形只决定"画在哪"，形状是相机的状态。
    cam->setAspect(32.0 / 18.0);
    RenderPass pass;
    vn::graphics::detail::PassNode::adopt(pass, std::move(pass_desc));

    // 线上的一遍：宿主自己驱一条 pass —— 描述 + 只含这一条 pass 的帧值（内部单 pass 工具，见 RenderPassExecute.hpp）
    vn::graphics::detail::executeSinglePass(pass, scene.get(), backend.get());

    // 值：同一件事描述成 PassDraw。
    vn::graphics::PassDraw described;
    ASSERT_TRUE(pass.describe(scene.get(), described));
    // The pass STATES a view; the frame boundary binds it to the content's publication and the expansion collects
    // it (see FrameExpand), and this test compares the value with what the live pass announced - so it takes both
    // steps too.
    vn::graphics::detail::PublicationStore publications;
    (void)scene->publish();
    vn::graphics::detail::bindSceneDraws(described, publications.sourceFor(*scene, publications.publicationFor(*scene)));
    vn::graphics::detail::expandPass(described);

    // —— pass 自己的四项事实 ——
    ASSERT_FALSE(backend->target_history.empty());
    EXPECT_EQ(described.target, backend->target_history.back()) << "目标：描述说的就是后端收到的";
    ASSERT_TRUE(described.viewport.has_value());
    EXPECT_EQ(described.viewport->x, backend->last_viewport[0]);
    EXPECT_EQ(described.viewport->y, backend->last_viewport[1]);
    EXPECT_EQ(described.viewport->width, backend->last_viewport[2]);
    EXPECT_EQ(described.viewport->height, backend->last_viewport[3]);
    ASSERT_TRUE(described.attachment_policy.has_value());
    EXPECT_EQ(backend->clear_calls, 1);
    EXPECT_EQ(described.attachment_policy->color, backend->last_clear_policy.color);
    EXPECT_EQ(described.attachment_policy->clear_depth, backend->last_clear_policy.clear_depth);
    EXPECT_EQ(described.state.depth, backend->pass_state.depth);
    EXPECT_EQ(described.state.polygonMode, backend->pass_state.polygonMode);
    EXPECT_DOUBLE_EQ(cam->aspect(), 32.0 / 18.0) << "形状是 CAMERA 的状态（描述里没有这个字段），投影与剔除读的是同一个数";

    // —— 一次绘制：相机、命令、灯，以及走的是哪条调用 ——
    ASSERT_EQ(described.packets.size(), 1u);
    const vn::graphics::DrawPacket& draw = described.packets.front();
    EXPECT_EQ(draw.kind, vn::graphics::DrawKind::Scene);
    ASSERT_FALSE(backend->render_cameras.empty());
    EXPECT_TRUE(draw.view.camera.view.isEqual(backend->render_cameras.back().view, 1e-12)) << "the view the frame carried";
    ASSERT_NE(draw.commands, nullptr);
    EXPECT_FALSE(draw.commands->empty()) << "三角形必须在里面，否则这条只验证了空集合相等";
    EXPECT_EQ(draw.commands->size(), backend->draw_item_counts.back());
    ASSERT_TRUE(draw.light_values != nullptr) << "有相机 ⇒ 灯一定被公告（哪怕是空的）";
    EXPECT_EQ(draw.light_values->size(), backend->last_light_count);
    EXPECT_EQ(backend->render_calls, 1);
    EXPECT_EQ(backend->program_draws, 0) << "场景档走 render()，不走全屏程序";
    // 程序覆盖是 PASS 的事实，不是"改写命令"：命令表就是收集来的那张共享表（一个字节都不改），覆盖随 PassDraw
    // 走，后端记录这条绘制调用时才对每条命令解析（见 PassDraw::program_override_description / FrameRecorder::render）。
    EXPECT_EQ(described.program_override_description, pass.program()->description());
    EXPECT_NE(draw.commands->front().program, pass.program()) << "命令表是共享的：改写它会让每一帧多复制一整张表";
    ASSERT_FALSE(backend->last_programs.empty());
    EXPECT_EQ(backend->last_programs.front(), pass.program()->description()) << "后端看到的是生效的程序";
}

TEST(PassDrawTest, WhatAFullscreenPassDescribesIsWhatItAnnounces)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto cam = vn::make_shared<Camera>();
    setupLookAtCamera(*cam);

    auto source = vn::make_shared<RenderTarget>();
    source->setSize(64, 36);
    source->attachColor(RenderTarget::ColorFormat::RGBA8);

    auto program = vn::graphics::fullscreenCopyProgram();
    PassDesc desc;
    desc.kind     = DrawKind::Fullscreen;
    desc.camera   = cam;
    desc.program  = program;
    desc.viewport = Viewport{ 0, 0, 16, 16 };
    RenderPass pass;
    vn::graphics::detail::PassNode::adopt(pass, std::move(desc));
    const vn::graphics::ImageSource resolved[]{ vn::graphics::ImageSource::producedTarget(source.get()) };
    detail::PassNode::resolveInputs(pass, resolved);

    vn::graphics::detail::executeSinglePass(pass, nullptr, backend.get()); // 没有场景：只有灯会读到它

    vn::graphics::PassDraw described;
    ASSERT_TRUE(pass.describe(nullptr, described)) << "有场景不是它的门禁：解析出源才是";
    vn::graphics::detail::expandPass(described);

    ASSERT_EQ(described.packets.size(), 1u);
    const vn::graphics::DrawPacket& draw = described.packets.front();
    EXPECT_EQ(draw.kind, vn::graphics::DrawKind::Fullscreen);
    EXPECT_EQ(draw.source, source.get());
    EXPECT_EQ(draw.program_description, program->description());
    EXPECT_EQ(described.program_override_description, nullptr)
        << "the pass-wide override is the Scene kind's frame-side field; a full-screen pass keeps its program on the packet";
    EXPECT_TRUE(draw.view.camera.view.isEqual(cam->viewMatrix(), 1e-12)) << "the pass' own view, as a value";
    EXPECT_FALSE(draw.light_values != nullptr) << "没有场景 ⇒ 不公告灯（\"没有场景\"不是关于光照的陈述）";
    EXPECT_EQ(backend->light_sets, 0);
    // 线上走的真的是全屏程序那条路，参数就是描述里那几个
    EXPECT_EQ(backend->program_draws, 1);
    EXPECT_EQ(backend->last_program_source, draw.source);
    EXPECT_EQ(backend->last_program, draw.program_description);
    EXPECT_TRUE(backend->last_program_camera.view.isEqual(draw.view.camera.view, 1e-12)) << "the same view the description stated";
    EXPECT_EQ(backend->render_calls, 0) << "全屏档走 drawFullscreenProgram()，不走 render()";
    // 清屏在构造里就关了：描述里没有 clear，线上也没收到 setClearPolicy（0 值不是"清了黑色"）
    EXPECT_FALSE(described.attachment_policy.has_value());
    EXPECT_EQ(backend->clear_calls, 0);
}

// "这条 pass 什么都不发"与"发了目标但没画"是两件事，且都要与今天一模一样：前者一个调用都不许发（连目标都不许 ——
// 一条没在画的 pass 不许宣称清屏、堆叠或占着目标），后者照发目标 / 视口 / 清屏，只是没有绘制。
TEST(PassDrawTest, APassWithNothingToIssueAnnouncesNothingAtAll)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto target = vn::make_shared<RenderTarget>();
    target->setSize(64, 36);
    target->attachColor(RenderTarget::ColorFormat::RGBA8);

    // ① 场景档 + 没有场景：什么都不发，描述说自己什么都不发
    PassDesc no_scene_desc;
    no_scene_desc.target = Target::explicitTarget(target);
    RenderPass no_scene;
    vn::graphics::detail::PassNode::adopt(no_scene, std::move(no_scene_desc));
    vn::graphics::PassDraw described;
    EXPECT_FALSE(no_scene.describe(nullptr, described));
    vn::graphics::detail::executeSinglePass(no_scene, nullptr, backend.get());
    EXPECT_TRUE(backend->target_history.empty()) << "一个调用都不许发，连目标都不许";
    EXPECT_EQ(backend->clear_calls, 0);
    EXPECT_EQ(backend->render_calls, 0);

    // ② 全屏档 + 源没解析出来：同上
    PassDesc no_source_desc;
    no_source_desc.kind   = DrawKind::Fullscreen;
    no_source_desc.program = vn::graphics::fullscreenCopyProgram();
    no_source_desc.target = Target::explicitTarget(target);
    RenderPass no_source;
    vn::graphics::detail::PassNode::adopt(no_source, std::move(no_source_desc));
    EXPECT_FALSE(no_source.describe(nullptr, described));
    vn::graphics::detail::executeSinglePass(no_source, nullptr, backend.get());
    EXPECT_TRUE(backend->target_history.empty());
    EXPECT_EQ(backend->program_draws, 0);

    // ③ 场景档 + 有场景但没有相机：照发目标与状态，只是没有绘制（与今天一致）
    auto scene     = vn::make_shared<Scene>();
    PassDesc no_camera_desc;
    no_camera_desc.target = Target::explicitTarget(target);
    RenderPass no_camera;
    vn::graphics::detail::PassNode::adopt(no_camera, std::move(no_camera_desc));
    vn::graphics::detail::executeSinglePass(no_camera, scene.get(), backend.get());
    EXPECT_EQ(backend->target_history.size(), 1u) << "它还在这一帧里：目标照发";
    EXPECT_EQ(backend->render_calls, 0) << "没有相机就没有绘制，也不会变成别的东西的绘制";
    vn::graphics::PassDraw camera_less;
    ASSERT_TRUE(no_camera.describe(scene.get(), camera_less));
    EXPECT_TRUE(camera_less.packets.empty()) << "描述用空 draws 说同一件事";
}

TEST(RenderEngineTest, AStoppedEngineLeavesTheDeviceItBorrowsAlone)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    backend->ok = true; // the creator brought it up (the engine never does, see the attach cases)
    ASSERT_TRUE(engine->initialize());
    EXPECT_TRUE(backend->ok);

    engine->shutdown();
    EXPECT_TRUE(backend->ok) << "the device belongs to its creator: an engine detaches, it never takes it down - a "
                                "shared device must not be torn down under the other engine";
}

TEST(RenderEngineTest, OneDeviceReportsIntoEveryEngineThatBorrowsIt)
{
    auto backend  = vn::make_shared<MockBackend>();
    auto engine_a = vn::make_shared<RenderEngine>();
    auto engine_b = vn::make_shared<RenderEngine>();
    engine_a->setDevice(backend);
    engine_b->setDevice(backend);

    backend->emitDiagnostic(DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest, u8"one for both");

    EXPECT_EQ(engine_a->diagnosticCount(), 1u) << "the first engine keeps counting: a second borrower does not take its route away";
    EXPECT_EQ(engine_b->diagnosticCount(), 1u);
    EXPECT_EQ(backend->diagnosticCount(), 1u) << "and the device's own count is the same history";

    // An engine that goes away takes its borrowed route with it, and leaves the other one working.
    engine_a.reset();
    backend->emitDiagnostic(DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest, u8"one for B");
    EXPECT_EQ(engine_b->diagnosticCount(), 2u);
}

TEST(RenderEngineTest, FullscreenPassProgramCarriesTheAttachmentItReads)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();
    auto cam = vn::make_shared<Camera>();

    // Producer: an MRT (multi-attachment) target published as one name.
    auto rt = vn::make_shared<RenderTarget>();
    rt->setSize(640, 360);
    rt->attachColor(RenderTarget::ColorFormat::RGBA8);   // att 0: albedo
    rt->attachColor(RenderTarget::ColorFormat::RGBA16F); // att 1: normal
    rt->attachDepth(RenderTarget::DepthFormat::D24);
    EXPECT_EQ(rt->colorCount(), 2);

    PassDesc producer_desc;
    producer_desc.camera      = cam;
    producer_desc.target      = Target::explicitTarget(rt);
    producer_desc.output      = Output::nameOnly(u8"GBuffer");
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -2);

    // Two consumers reading different colour attachments of the same target: the ATTACHMENT is the
    // program's sampler binding (the fullscreen program ABI — binding i reads attachment i), so the two
    // passes differ by the program they name, not by a backend-side index.
    auto albedo_program = vn::graphics::fullscreenCopyProgram(0);
    auto normal_program = vn::graphics::fullscreenCopyProgram(1);
    EXPECT_NE(albedo_program->name(), normal_program->name());

    PassDesc albedo_desc;
    albedo_desc.kind        = DrawKind::Fullscreen;
    albedo_desc.camera      = cam;
    albedo_desc.program     = albedo_program;
    albedo_desc.inputs      = { ImageInput::byName(u8"GBuffer") };
    const auto albedo       = vn::test::applyPassForTest(engine, std::move(albedo_desc), 100);

    PassDesc normal_desc;
    normal_desc.kind        = DrawKind::Fullscreen;
    normal_desc.camera      = cam;
    normal_desc.program     = normal_program;
    normal_desc.inputs      = { ImageInput::byName(u8"GBuffer") };
    const auto normal       = vn::test::applyPassForTest(engine, std::move(normal_desc), 101);

    const int before = backend->program_draws;
    engine->frame();

    // Both resolved the published target (the MRT target is handed over, not copied) and each drew
    // through its own program.
    EXPECT_EQ(albedo->sourceTarget(), rt.get());
    EXPECT_EQ(normal->sourceTarget(), rt.get());
    EXPECT_EQ(backend->program_draws, before + 2);
    EXPECT_EQ(backend->last_program_source, rt.get());
    EXPECT_EQ(backend->last_program, normal_program->description()); // the later pass read attachment 1
}

TEST(RenderEngineTest, FullscreenPassProgramSamplesMrtForDeferredLighting)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();
    auto cam = vn::make_shared<Camera>();

    // Producer: an MRT G-buffer target published as one name.
    auto rt = vn::make_shared<RenderTarget>();
    rt->setSize(640, 360);
    rt->attachColor(RenderTarget::ColorFormat::RGBA8);
    rt->attachColor(RenderTarget::ColorFormat::RGBA16F);
    rt->attachColor(RenderTarget::ColorFormat::RGBA16F);
    rt->attachDepth(RenderTarget::DepthFormat::D24);
    EXPECT_EQ(rt->colorCount(), 3);
    PassDesc producer_desc;
    producer_desc.camera      = cam;
    producer_desc.target      = Target::explicitTarget(rt);
    producer_desc.output      = Output::nameOnly(u8"GBuffer");
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -3);

    // Lighting consumer: a FullscreenPass carrying a fragment program samples the
    // whole MRT source (all attachments) through the backend.
    auto        program = vn::make_shared<ShaderProgram>();
    ShaderStage fs;
    fs.type   = ShaderStageType::Fragment;
    fs.source = u8"#version 450\n"
                u8"layout(location = 0) in vec2 vn_uv;\n"
                u8"layout(location = 0) out vec4 out_color;\n"
                u8"void main() { out_color = vec4(vn_uv, 0.0, 1.0); }\n";
    program->addStage(fs);

    PassDesc light_desc;
    light_desc.kind        = DrawKind::Fullscreen;
    light_desc.camera      = cam;
    light_desc.program     = program;
    light_desc.inputs      = { ImageInput::byName(u8"GBuffer") };
    const auto light       = vn::test::applyPassForTest(engine, std::move(light_desc), 100);
    EXPECT_EQ(light->program(), program.get());

    const int before = backend->program_draws;
    engine->frame();

    // The fullscreen program pass asked the backend to draw through the
    // lighting program, sampling the MRT source under the pass camera.
    EXPECT_EQ(backend->program_draws, before + 1);
    EXPECT_EQ(backend->last_program_source, rt.get());
    EXPECT_EQ(backend->last_program, program->description());
    EXPECT_TRUE(backend->last_program_camera.view.isEqual(cam->viewMatrix(), 1e-12));
}

// ============ Light ============

TEST(LightTest, ConeAnglesRefuseImpossibleValues)
{
    auto spot = Light::createSpot(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, -1.0), 30.0, 60.0, 50.0F);
    EXPECT_THROW(spot->setInnerConeAngle(61.0), std::invalid_argument);
    EXPECT_THROW(spot->setInnerConeAngle(-1.0), std::invalid_argument);
    EXPECT_THROW(spot->setOuterConeAngle(91.0), std::invalid_argument);
    EXPECT_THROW(spot->setOuterConeAngle(20.0), std::invalid_argument);
    EXPECT_DOUBLE_EQ(spot->innerConeAngle(), 30.0) << "a refused setter leaves the light unchanged";
    EXPECT_DOUBLE_EQ(spot->outerConeAngle(), 60.0);

    auto narrow = Light::createSpot(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, -1.0), 5.0, 10.0, 50.0F);
    EXPECT_DOUBLE_EQ(narrow->innerConeAngle(), 5.0) << "a narrow cone below the default inner angle constructs";
    EXPECT_DOUBLE_EQ(narrow->outerConeAngle(), 10.0);
    EXPECT_THROW((void)Light::createSpot(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, -1.0), 30.0, 20.0), std::invalid_argument);
}

TEST(LightTest, AmbientFactoryDefaults)
{
    auto light = Light::createAmbient();
    ASSERT_NE(light, nullptr);
    EXPECT_EQ(light->type(), LightType::Ambient);
    EXPECT_TRUE(light->isEnabled());
    EXPECT_FALSE(light->hasDirection());
    // White, full intensity by default.
    EXPECT_FLOAT_EQ(light->color().r, 1.0f);
    EXPECT_FLOAT_EQ(light->intensity(), 1.0f);
    EXPECT_FALSE(light->isCastingShadow());
}

TEST(LightTest, DirectionalFactoryCarriesDirection)
{
    const vn::math::Vec3d dir(0.2, -0.5, -0.8);
    auto                  light = Light::createDirectional(dir);
    ASSERT_NE(light, nullptr);
    EXPECT_EQ(light->type(), LightType::Directional);
    EXPECT_TRUE(light->hasDirection());
    EXPECT_EQ(light->direction(), dir);

    light->setDirection(vn::math::Vec3d(1.0, 0.0, 0.0));
    EXPECT_EQ(light->direction(), vn::math::Vec3d(1.0, 0.0, 0.0));
}

TEST(LightTest, Setters)
{
    auto light = Light::createAmbient();
    light->setName(u8"key_light");
    EXPECT_EQ(light->name(), u8"key_light");
    light->setEnabled(false);
    EXPECT_FALSE(light->isEnabled());
    light->setColor(Colorf(0.2f, 0.4f, 0.6f));
    EXPECT_FLOAT_EQ(light->color().r, 0.2f);
    light->setIntensity(2.5f);
    EXPECT_FLOAT_EQ(light->intensity(), 2.5f);
    light->setCastShadow(true);
    EXPECT_TRUE(light->isCastingShadow());
}

TEST(LightTest, SettersMoveTheRevisionOnlyWhenAValueChanges)
{
    auto light = Light::createDirectional(vn::math::Vec3d(0.0, 0.0, -1.0));
    const std::uint64_t initial = light->revision();
    EXPECT_EQ(initial, 1U) << "a fresh light starts at its construction revision";

    const Colorf         color    = light->color();
    const ShadowSettings settings = light->shadowSettings();
    light->setName(u8"sun");
    light->setEnabled(light->isEnabled());
    light->setColor(color);
    light->setIntensity(light->intensity());
    light->setDirection(light->direction());
    light->setPosition(light->position());
    light->setRange(light->range());
    light->setInnerConeAngle(light->innerConeAngle());
    light->setOuterConeAngle(light->outerConeAngle());
    light->setCastShadow(light->isCastingShadow());
    light->setShadowSettings(settings);
    light->setShadowResolution(settings.resolution);
    light->setShadowBias(settings.bias);
    light->setShadowStrength(settings.strength);
    EXPECT_EQ(light->revision(), initial) << "re-applying the values a light already holds and renaming it are not edits";

    light->setColor(Colorf(0.2f, 0.4f, 0.6f));
    EXPECT_EQ(light->revision(), initial + 1U);
    light->setColor(Colorf(0.2f, 0.4f, 0.6f));
    EXPECT_EQ(light->revision(), initial + 1U) << "the second assignment changes nothing";
    light->setShadowBias(settings.bias + 0.001F);
    EXPECT_EQ(light->revision(), initial + 2U);
}

TEST(SceneTest, LightSlots)
{
    Scene scene;
    EXPECT_FALSE(scene.hasLights());
    EXPECT_TRUE(scene.lights().empty());

    auto ambient = Light::createAmbient();
    auto sun     = Light::createDirectional(vn::math::Vec3d(0.0, -1.0, 0.0));
    scene.addLight(ambient);
    scene.addLight(sun);
    EXPECT_TRUE(scene.hasLights());
    ASSERT_EQ(scene.lights().size(), 2u);
    EXPECT_EQ(scene.lights()[0].get(), ambient.get());
    EXPECT_EQ(scene.lights()[1].get(), sun.get());

    // Null lights are ignored.
    scene.addLight(nullptr);
    EXPECT_EQ(scene.lights().size(), 2u);

    scene.removeLight(sun.get());
    EXPECT_EQ(scene.lights().size(), 1u);
    scene.clearLights();
    EXPECT_FALSE(scene.hasLights());
    EXPECT_TRUE(scene.lights().empty());
}

namespace
{

} // namespace

/*
 * @brief `execute()` is sugar over `describe()`, and a pass is a value whose kind decides what it describes.
 *
 * There is no subclass hook: the node is the engine's one pass type, its kind comes from the declaration, and
 * `execute()` hands the backend the one-pass frame that description makes - the same executor entry the engine uses.
 * A pass that describes nothing (a Scene pass with no scene) hands over no frame at all.
 */
TEST(RenderPassTest, ExecuteIsSugarOverDescribeAndHandsOverAOnePassFrame)
{
    auto camera  = vn::make_shared<Camera>();
    auto scene   = vn::make_shared<Scene>();
    auto backend = vn::make_shared<MockBackend>();

    RenderPass pass;
    PassDesc   pass_desc;
    pass_desc.camera = camera;
    vn::graphics::detail::PassNode::adopt(pass, std::move(pass_desc));

    vn::graphics::detail::executeSinglePass(pass, scene.get(), backend.get());
    ASSERT_EQ(backend->pass_entries.size(), 1U) << "execute hands over a one-pass frame";
    EXPECT_EQ(backend->pass_entries[0], &pass);

    // Nothing to describe is not a frame: a Scene pass with no scene issues nothing at all.
    vn::graphics::detail::executeSinglePass(pass, nullptr, backend.get());
    EXPECT_EQ(backend->pass_entries.size(), 1U) << "a pass that issues nothing hands over nothing";
}

TEST(RenderPassTest, ExecuteForwardsSceneLights)
{
    auto backend = vn::make_shared<MockBackend>();
    auto scene   = vn::make_shared<Scene>();
    auto camera  = vn::make_shared<Camera>();
    auto light   = Light::createAmbient();

    PassDesc pass_desc;
    pass_desc.camera = camera;
    RenderPass pass;
    vn::graphics::detail::PassNode::adopt(pass, std::move(pass_desc));
    vn::graphics::detail::executeSinglePass(pass, scene.get(), backend.get());
    // No lights on the scene -> an empty light set is forwarded.
    EXPECT_GE(backend->light_sets, 1);
    EXPECT_EQ(backend->last_light_count, 0u);

    scene->addLight(light);
    const int before = backend->light_sets;
    vn::graphics::detail::executeSinglePass(pass, scene.get(), backend.get());
    EXPECT_GT(backend->light_sets, before);
    EXPECT_EQ(backend->last_light_count, 1u);
    ASSERT_TRUE(backend->last_light.has_value());
    EXPECT_EQ(backend->last_light->color, light->value().color) << "the announced light is the scene's, by value";
}

TEST(LightTest, ShadowSettingsDefaultsAndSetters)
{
    auto sun = Light::createDirectional(vn::math::Vec3d(0.0, -1.0, 0.0));
    EXPECT_FALSE(sun->isCastingShadow());

    const auto& defaults = sun->shadowSettings();
    EXPECT_EQ(defaults.resolution, 1024u);
    EXPECT_FLOAT_EQ(defaults.bias, 0.002f);
    EXPECT_FLOAT_EQ(defaults.strength, 1.0f) << "a map dims its light completely unless the host says otherwise";

    sun->setCastShadow(true);
    EXPECT_TRUE(sun->isCastingShadow());
    sun->setShadowResolution(2048);
    sun->setShadowBias(0.01f);
    sun->setShadowStrength(0.4f);
    EXPECT_EQ(sun->shadowSettings().resolution, 2048u);
    EXPECT_FLOAT_EQ(sun->shadowSettings().bias, 0.01f);
    EXPECT_FLOAT_EQ(sun->shadowSettings().strength, 0.4f);
    EXPECT_FLOAT_EQ(sun->value().shadow_strength, 0.4f) << "the value a frame carries is the light's own strength";
}

TEST(LightRigTest, CastingIsStatedByTheRigAndNoPresetCastsOnItsOwn)
{
    // A rig holds DESCRIPTIONS, so the only two things that can decide "this light casts" are the entry's own field and
    // the rig-level verb that marks the first directional entry. The presets must stay silent: a shadow is a whole
    // extra depth pass, and a preset that quietly turned it on would decide that for every host that adds it.
    auto plain = vn::make_shared<Scene>();
    LightRig::studio().addTo(*plain);
    ASSERT_EQ(plain->lights().size(), 3u) << "one ambient fill plus a key and a fill light";
    for (const auto& light : plain->lights()) {
        EXPECT_FALSE(light->isCastingShadow()) << "a preset that casts nothing leaves the pass out of the picture";
    }

    // ONE caster, not every directional entry: the built-in shadow pass serves one light (one map per chain), so the
    // rig marks the light that pass would be built for.
    auto casting = vn::make_shared<Scene>();
    LightRig::studio().castShadow().addTo(*casting);
    ASSERT_EQ(casting->lights().size(), 3u);
    int casters = 0;
    for (const auto& light : casting->lights()) {
        if (!light->isCastingShadow()) {
            continue;
        }
        ++casters;
        EXPECT_TRUE(light->hasDirection()) << "only a directional or spot light has a light camera the pass can build";
    }
    EXPECT_EQ(casters, 1) << "the first directional entry is the rig's caster, and it is the only one";

    // The single-light preset answers the same way, and the mark can be taken back (the verb is a value, not a latch).
    LightRig single = LightRig::directionalFromView();
    single.castShadow();
    auto lit = vn::make_shared<Scene>();
    single.addTo(*lit);
    ASSERT_EQ(lit->lights().size(), 1u);
    EXPECT_TRUE(lit->lights().front()->isCastingShadow());

    single.castShadow(false);
    auto unlit = vn::make_shared<Scene>();
    single.addTo(*unlit);
    ASSERT_EQ(unlit->lights().size(), 1u);
    EXPECT_FALSE(unlit->lights().front()->isCastingShadow());
}

namespace
{

/** @brief Finds the first depth-only target in the recorded target history. */
bool hasDepthOnlyShadow(const std::vector<RenderTarget*>& history)
{
    for (const auto* target : history) {
        if (target != nullptr && target->hasDepth() && !target->hasColor()) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(RenderEngineTest, ShadowPassIsJustARegisteredScenePass)
{
    // Design B: the engine has no shadow subsystem and no auto scheduling. A
    // depth-only "shadow" pass is expressed like any other scene pass - a
    // RenderPass with its own light-view camera, a depth-only render target,
    // a negative order and the shadow-casting content - and is ordered before
    // the window pass by order alone.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    content->setRoot(makeTriangleNode(Vec3d(0.0, 0.0, 0.0), nullptr));

    auto cam  = vn::make_shared<Camera>();
    PassDesc main_desc;
    main_desc.camera  = cam;
    main_desc.content = content;
    (void)vn::test::applyPassForTest(engine, std::move(main_desc), 0); // window pass (null target).

    // Explicit depth-only shadow pass: a light-view camera + depth-only
    // target, running before the window pass (order < 0). No engine magic.
    auto light_cam = vn::make_shared<Camera>();
    light_cam->lookAt(Vec3d(5, 5, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    light_cam->setOrthographic(-3, 3, -3, 3, 0.1, 20.0);
    auto depth = vn::make_shared<RenderTarget>();
    depth->setSize(1024, 1024);
    depth->attachDepth(RenderTarget::DepthFormat::D24);
    PassDesc shadow_desc;
    shadow_desc.name        = u8"shadow";
    shadow_desc.camera      = light_cam;
    shadow_desc.target      = Target::explicitTarget(depth);
    shadow_desc.attachments = AttachmentPolicy{}; // clear both: the map has no colour attachment to lose
    shadow_desc.content     = content;
    (void)vn::test::applyPassForTest(engine, std::move(shadow_desc), -5);

    EXPECT_EQ(engine->passCount(), 2u);

    // THE HOST PUBLISHES (see Scene::publish): both passes draw the same picture.
    (void)content->publish();

    const int renders_before = backend->render_calls;
    engine->frame();
    // Depth-only shadow pass + window pass.
    EXPECT_EQ(backend->render_calls - renders_before, 2);
    EXPECT_TRUE(hasDepthOnlyShadow(backend->target_history));
    // The depth-only pass ran before the window (null target) pass.
    ASSERT_GE(backend->target_history.size(), 2u);
    EXPECT_NE(backend->target_history[0], nullptr);
    EXPECT_TRUE(backend->target_history[0]->hasDepth() && !backend->target_history[0]->hasColor());
    EXPECT_EQ(backend->target_history[1], nullptr);
}

TEST(PassChainTest, OffscreenToScreenBuildsExpectedChain)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    // The off-screen recipe needs an explicit view camera and explicit content
    // for its scene pass.
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();
    auto chain   = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    ASSERT_TRUE(addOffscreenToScreen(*chain,
                                     cam,
                                     content,
                                     u8"SceneColor",
                                     640,
                                     360,
                                     RenderTarget::ColorFormat::RGBA8,
                                     RenderTarget::DepthFormat::D24,
                                     Viewport{ 8, 8, 320, 180 }));
    EXPECT_EQ(engine->passCount(), 0u) << "the recipe declares rows on the chain; apply commits them";
    ASSERT_TRUE(chain->apply().applied());
    // The recipe declares the off-screen (order < 0) + screen (order > 0) pair.
    EXPECT_EQ(engine->passCount(), 2u);

    // The PiP row is asked for by the slot name it presents.
    auto screen = chain->passByRole(u8"SceneColor");
    ASSERT_NE(screen, nullptr);

    // The recipe NAMES the copy program on the pass it just built (the SDK's own recipes do not get
    // an implicit copy either — they pin the SDK program instead).
    EXPECT_NE(screen->program(), nullptr);
    EXPECT_EQ(screen->program()->name(), vn::graphics::fullscreenCopyProgram()->name());

    const int draws_before = backend->program_draws;
    engine->frame();
    // The full-screen pass drew the published off-screen target exactly once, through that program.
    EXPECT_EQ(backend->program_draws - draws_before, 1);
    EXPECT_EQ(screen->sourceTarget(), engine->resolve(u8"SceneColor"));
    ASSERT_NE(engine->resolve(u8"SceneColor"), nullptr);
    EXPECT_TRUE(engine->resolve(u8"SceneColor")->hasColor());

    chain = nullptr;
    EXPECT_EQ(engine->passCount(), 0u) << "both rows leave with the chain that owns them";
}

/*
 * @brief Two previews on one chain ask for their PiP rows by their own slot names and leave together.
 */
TEST(PassChainTest, TwoOffscreenPreviewsShareAChainWithoutLeakingRows)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();
    auto chain   = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    ASSERT_TRUE(addOffscreenToScreen(*chain, cam, content, u8"First", 320, 180,
                                     RenderTarget::ColorFormat::RGBA8, RenderTarget::DepthFormat::D24,
                                     Viewport{ 4, 4, 160, 90 }));
    ASSERT_TRUE(addOffscreenToScreen(*chain, cam, content, u8"Second", 320, 180,
                                     RenderTarget::ColorFormat::RGBA8, RenderTarget::DepthFormat::D24,
                                     Viewport{ 168, 4, 160, 90 }));
    ASSERT_TRUE(chain->apply().applied());
    EXPECT_EQ(engine->passCount(), 4u);
    EXPECT_NE(chain->passByRole(u8"First"), nullptr);
    EXPECT_NE(chain->passByRole(u8"Second"), nullptr);
    EXPECT_NE(chain->passByRole(u8"First"), chain->passByRole(u8"Second"));

    chain = nullptr;
    EXPECT_EQ(engine->passCount(), 0u) << "both preview pairs leave with the chain that owns them";
}

/*
 * @brief Re-anchoring the PiP is the chain's commit verb: inside a frame it answers Busy and keeps the row.
 *
 * The recipe itself declares rows; the commit (apply / restate) is the host's verb, so the refusal answer and the
 * shape live in one place - ChainOutcome - instead of being inferred from a node lookup.
 */
TEST(PassChainTest, OffscreenToScreenReanchorAnswersTheChainCommit)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    // NEVER PUBLISHED, so this frame's compile reports it - that report is the hook this case needs.
    auto first_content = vn::make_shared<Scene>();
    auto first_camera  = vn::make_shared<Camera>();
    auto chain         = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
    ASSERT_TRUE(addOffscreenToScreen(*chain, first_camera, first_content, u8"SceneColor", 320, 180,
                                     RenderTarget::ColorFormat::RGBA8, RenderTarget::DepthFormat::D24,
                                     Viewport{ 8, 8, 160, 90 }));
    ASSERT_TRUE(chain->apply().applied());
    auto screen = chain->passByRole(u8"SceneColor");
    ASSERT_NE(screen, nullptr);

    PassDesc     moved = screen->declaration();
    moved.viewport     = Viewport{ 24, 24, 160, 90 };
    ChainOutcome from_inside{ ChainOutcome::Status::Applied };
    bool         asked = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (asked) {
            return; // the refusal's own report arrives through the same sink
        }
        asked       = true;
        from_inside = chain->restate(moved);
    });

    engine->frame();
    ASSERT_TRUE(asked) << "the case rests on the compile reporting from inside its own build";
    EXPECT_TRUE(from_inside.refused()) << "a chain commit inside a frame answers Busy, not a lookup's old node";
    EXPECT_EQ(from_inside.refusal, PlanRefusal::Busy);
    EXPECT_EQ(engine->pass(u8"SceneColor_pip")->camera(), first_camera.get()) << "the frame kept the declaration it was built from";
    const Viewport kept = screen->declaration().viewport.value_or(Viewport{});
    EXPECT_EQ(kept.x, 8);
    EXPECT_EQ(kept.y, 8);
    EXPECT_EQ(kept.width, 160);
    EXPECT_EQ(kept.height, 90);
}

TEST(PassChainTest, ForwardPathBuildsWindowPass)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;
    auto pipeline   = BuiltinPipeline::build(engine, options);

    ASSERT_NE(pipeline, nullptr);
    ASSERT_NE(pipeline->presentingPass(), nullptr);
    EXPECT_EQ(engine->passCount(), 1u);
    // One pass, and the plan says what it is: the window pass drawing the bound content through the chain's
    // camera to the backbuffer, clearing the window grey - the frame's shape in one line instead of three
    // assertions about a handle.
    const FrameTable plan = engine->frameTable();
    ASSERT_EQ(plan.passes.size(), 1u);
    EXPECT_EQ(plan.passes[0].pass, pipeline->presentingPass().get());
    EXPECT_EQ(plan.passes[0].name, u8"main");
    EXPECT_EQ(plan.passes[0].content, content.get());
    EXPECT_EQ(plan.passes[0].camera, cam.get());
    EXPECT_EQ(plan.passes[0].target, nullptr) << "no target: the window";
    EXPECT_TRUE(plan.passes[0].clears_color);
    EXPECT_EQ(engine->contentOf(pipeline->presentingPass()), content.get());
    EXPECT_EQ(pipeline->target(BuiltinPipeline::kGBufferTarget), nullptr);
}

/**
 * @brief A chain every pass of which is placed by a STAGE, not by a hand-picked number.
 *
 * The stage table is what lets an effect enter relative to the passes it serves; it is only worth
 * anything if the assembled passes actually land in the order the stages state.
 */
TEST(PassChainTest, StagesOrderThePasses)
{
    EXPECT_LT(passStageOrder(PassStage::Depth), passStageOrder(PassStage::Geometry));
    EXPECT_LT(passStageOrder(PassStage::Geometry), passStageOrder(PassStage::Effect));
    EXPECT_LT(passStageOrder(PassStage::Effect), passStageOrder(PassStage::Shading));
    EXPECT_LT(passStageOrder(PassStage::Shading), passStageOrder(PassStage::Transparent));
    EXPECT_LT(passStageOrder(PassStage::Transparent), passStageOrder(PassStage::Present));
    EXPECT_LT(passStageOrder(PassStage::Present), passStageOrder(PassStage::Overlay));
    EXPECT_LT(passStageOrder(PassStage::Overlay), passStageOrder(PassStage::Preview));
}

/**
 * @brief Dropping the chain handle takes its passes out of the frame.
 *
 * The engine keeps its own reference to every registered pass, so a handle that only held
 * references would leave its passes running with nobody able to name them (the defect the
 * chain's ownership exists to close). Removing the passes is the handle's job, and the count
 * going back to zero is what says it happened.
 */
TEST(PassChainTest, DroppingTheChainUnregistersItsPasses)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    {
        BuiltinPipelineDesc opts;
        opts.camera           = cam;
        opts.content          = content;
        opts.path             = ShadingPath::Deferred;
        opts.offscreen_width  = 64;
        opts.offscreen_height = 64;
        auto pipeline         = BuiltinPipeline::build(engine, opts);
        ASSERT_NE(pipeline, nullptr);
        EXPECT_EQ(engine->passCount(), 2u); // G-buffer + lighting
        EXPECT_TRUE(drawsToWindow(pipeline->presentingPass(), cam));
    }
    EXPECT_EQ(engine->passCount(), 0u) << "a dropped pipeline must not leave its passes registered";
}

/**
 * @brief A chain that outlives its engine neither keeps it alive nor calls into it.
 *
 * The chain borrows the engine through a `wptr<RenderEngine>` because its passes live in the engine's list
 * and it must be able to reach that list - but a chain owning its engine from below would invert ownership: a
 * released engine would live on for as long as any chain it once served. So the two halves are asserted together:
 * the chain takes NO reference (useCount stays at its owner's one), and once the owner drops the engine the
 * borrow answers nothing (engine()), which is what makes using the chain afterwards a no-op instead of a call
 * into freed memory.
 */
TEST(PassChainTest, AChainOutlivingItsEngineNeitherHoldsNorCallsIntoIt)
{
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    sptr<PassChain> pipeline;
    {
        auto owner = vn::make_shared<RenderEngine>();

        BuiltinPipelineDesc desc;
        desc.camera  = cam;
        desc.content = content;
        pipeline     = BuiltinPipeline::build(owner, desc);
        ASSERT_NE(pipeline, nullptr);

        EXPECT_TRUE(pipeline->isValid());
        EXPECT_EQ(owner.useCount(), 1u) << "a pipeline borrows the engine it draws through, it does not own it";
    }

    EXPECT_FALSE(pipeline->isValid()) << "the engine is gone, so the borrow answers nothing rather than dangling";

    // Everything a host could still call on the kept chain has to survive that: the engine is the only place these
    // would have reached, and each one asks its weak handle first.
    EXPECT_FALSE(pipeline->setShadingMode(ShadingMode::Wireframe).applied())
        << "a declaration is restated through the engine's plan: with the engine gone there is no table to state it in";
    EXPECT_FALSE(pipeline->setPassEnabled(BuiltinPipeline::kGizmoRole, true).applied()) << "no gizmo was built; the refusal has nobody to report to";
    pipeline.reset(); // unregistering its passes is a no-op: the engine took them with it
}

TEST(PassChainTest, AShadowThisChainCannotShadeIsReported)
{
    // A shadow is asked for by the LIGHT that casts it (Light::isCastingShadow) rather than by a preset
    // name, because the light outlives any one chain and a scene may be drawn by several. Both
    // paths BUILD that shadow (the same pass, one implementation) — what a chain still cannot do
    // is shade with a map it was never given a program for, and THAT is what is reported: a host that
    // supplied its own deferred lighting program gets no shadow pass (the shading is theirs), and
    // saying so is the difference between a picture they asked for and one that quietly differs.
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;

    // Nothing asked for: nothing to report.
    ASSERT_NE(BuiltinPipeline::build(engine, options), nullptr);
    EXPECT_TRUE(reported.empty());

    content->addLight(Light::createDirectional());
    ASSERT_NE(BuiltinPipeline::build(engine, options), nullptr);
    EXPECT_TRUE(reported.empty()) << "a light that casts no shadow asks for nothing";

    content->lights().front()->setCastShadow(true);
    auto forward = BuiltinPipeline::build(engine, options);
    ASSERT_NE(forward, nullptr);
    // The FORWARD path HONOURS the request (S2b): the shadow pass is built and the content pass
    // declares its map as an input, so there is nothing to report. Whether that shadow then reaches
    // the picture is decided by the content PROGRAM — the set declares the ABI and the program has to
    // use it — which is a per-drawable question the backend answers (see the shipped backend's
    // "declares no vn_shadow_map" content refusal).
    EXPECT_TRUE(reported.empty()) << "the forward path builds the shadow pass, so it has nothing to report";
    EXPECT_NE(forward->presentingPass(), nullptr);
    EXPECT_EQ(forward->target(BuiltinPipeline::kGBufferTarget), nullptr);

    // THE SHADOW IS AN INPUT LIKE ANY OTHER, and the frame table says so: while the map was stated by object
    // alone, a reader of the table could not see that 'main' samples it at all (T56).
    bool map_in_table = false;
    for (const PassRow& row : engine->frameTable().passes) {
        for (const String& input : row.inputs) {
            map_in_table = map_in_table || input.find(u8"target:shadow_map") != String::npos;
        }
    }
    EXPECT_TRUE(map_in_table) << "the map the content pass declares is stated by the row that reads it";

    // The SAME request on the deferred path is honoured the same way: the pass is built, so there is
    // nothing to report. A report here — which the unconditional report this replaced produced — tells
    // the host its picture is unshadowed while it is shadowed, i.e. the one thing a diagnostic must
    // not do.
    reported.clear();
    BuiltinPipelineDesc opts;
    opts.camera           = cam;
    opts.content          = content;
    opts.path             = ShadingPath::Deferred;
    opts.offscreen_width  = 64;
    opts.offscreen_height = 64;
    auto deferred         = BuiltinPipeline::build(engine, opts);
    ASSERT_NE(deferred, nullptr);
    EXPECT_TRUE(reported.empty()) << "the deferred path built the shadow, so it has nothing to report";
    EXPECT_NE(deferred->target(BuiltinPipeline::kGBufferTarget), nullptr);

    // A host-supplied lighting program is the one case left: the shading is theirs, so the shadow map
    // they would not read is not built, and that IS reported.
    reported.clear();
    opts.lighting_program = vn::make_shared<ShaderProgram>();
    ASSERT_NE(BuiltinPipeline::build(engine, opts), nullptr);
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported[0].severity, DiagnosticSeverity::Warning);
    EXPECT_EQ(reported[0].category, DiagnosticCategory::UnsupportedRequest);
    EXPECT_NE(reported[0].message.find(u8"no shadow pass"), vn::String::npos);

    // A disabled light asks for nothing, even with the flag still set.
    reported.clear();
    content->lights().front()->setEnabled(false);
    ASSERT_NE(BuiltinPipeline::build(engine, options), nullptr);
    EXPECT_TRUE(reported.empty());
}

TEST(PassChainTest, TheBuiltInChainsShadowBoundaryNamesItsThreeCases)
{
    // The built-in chain's shadow boundary is a CAPABILITY, not an accident, so each way of falling outside it is
    // reported in its own words: a SECOND caster (one map per chain), a POINT caster (six faces, backlog S6) and a
    // path with no shading to shadow (covered by AShadowThisChainCannotShadeIsReported). A single "N lights cast
    // nothing" leaves a host unable to tell a typo from a design limit.
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;

    // ONE map per chain: the first caster is built, the second is what the report is about.
    auto sun  = Light::createDirectional();
    auto fill = Light::createDirectional();
    sun->setCastShadow(true);
    fill->setCastShadow(true);
    content->addLight(sun);
    content->addLight(fill);

    ASSERT_NE(BuiltinPipeline::build(engine, options), nullptr);
    ASSERT_EQ(reported.size(), 1u) << "one report, and it is about the SECOND caster";
    EXPECT_EQ(reported[0].category, DiagnosticCategory::UnsupportedRequest);
    EXPECT_NE(reported[0].message.find(u8"ONE shadow map"), vn::String::npos);
    EXPECT_NE(reported[0].message.find(u8"1 shadow-casting light(s) are not built"), vn::String::npos);

    // A POINT caster is not "a second caster": it has no face this pipeline can map, and the sentence says which
    // limit it hit - the difference between "add another pass" and "the ABI has no cube yet".
    reported.clear();
    content->clearLights();
    auto point = Light::createPoint(Vec3d(0.0, 0.0, 2.0), 10.0F);
    point->setCastShadow(true);
    content->addLight(point);

    ASSERT_NE(BuiltinPipeline::build(engine, options), nullptr);
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_NE(reported[0].message.find(u8"point light(s) cast nothing"), vn::String::npos);
    EXPECT_NE(reported[0].message.find(u8"backlog S6"), vn::String::npos);

    // Both limits at once are two facts, so two reports: a second caster has no map, and a point has no face.
    reported.clear();
    content->clearLights();
    auto first       = Light::createDirectional();
    auto second      = Light::createDirectional();
    auto point_light = Light::createPoint(Vec3d(0.0, 0.0, 2.0), 10.0F);
    first->setCastShadow(true);
    second->setCastShadow(true);
    point_light->setCastShadow(true);
    content->addLight(first);
    content->addLight(second);
    content->addLight(point_light);

    ASSERT_NE(BuiltinPipeline::build(engine, options), nullptr);
    EXPECT_EQ(reported.size(), 2u) << "the second caster and the point caster are separate reasons";
}

TEST(PassChainTest, APictureThatShowsNoShadowsBuildsNoneAndSaysNothing)
{
    // SHADOWS ARE TWO ANSWERS: the light states which shadow it wants (Light::setCastShadow + ShadowSettings), the
    // PICTURE states whether it shows shadows at all (BuiltinPipelineDesc::shadows). The default picture shows them, so
    // a gap is reported in its own words; the suppressed picture builds nothing, nominates nobody, and reports nothing -
    // telling a host its picture is unshadowed when it ASKED for that would be the one thing a diagnostic must not do.
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    auto sun  = Light::createDirectional();
    auto fill = Light::createDirectional();
    sun->setCastShadow(true);
    fill->setCastShadow(true);
    content->addLight(sun);
    content->addLight(fill);

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;

    auto shadowed = BuiltinPipeline::build(engine, options);
    ASSERT_NE(shadowed, nullptr);
    EXPECT_NE(shadowed->passByRole(BuiltinPipeline::kShadowRole), nullptr) << "the default picture honours the light's request";
    ASSERT_EQ(reported.size(), 1u) << "one map per chain: the second caster is the gap it names";

    reported.clear();
    options.shadows = false;
    auto unshadowed = BuiltinPipeline::build(engine, options);
    ASSERT_NE(unshadowed, nullptr) << "a picture that shows no shadows is still a picture";
    EXPECT_EQ(unshadowed->passByRole(BuiltinPipeline::kShadowRole), nullptr) << "no map, so no pass to fill it";
    EXPECT_TRUE(reported.empty()) << "the request the picture itself switched off is not a gap";
    EXPECT_NE(unshadowed->presentingPass(), nullptr) << "the content is still drawn - just without its shadow";
}

TEST(PassChainTest, AMultisampledForwardPictureIsBakedAndPresented)
{
    // A swap chain's sample count belongs to the platform, so a multisampled forward picture is an OFF-SCREEN target
    // plus a copy - and the recipe must point the chain at the pass that DRAWS, or a shading mode would land on the
    // copy (which has one triangle and no geometry to shade).
    auto backend                    = vn::make_shared<MockBackend>();
    backend->capability_max_samples = 4;
    auto engine                     = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;
    options.samples = 4;

    auto picture = BuiltinPipeline::build(engine, options);
    ASSERT_NE(picture, nullptr) << "4 samples is inside what this device offers";
    EXPECT_TRUE(reported.empty());

    const sptr<RenderTarget> target = picture->target(BuiltinPipeline::kPictureTarget);
    ASSERT_NE(target, nullptr) << "the recipe publishes the picture it bakes";
    EXPECT_EQ(target->samples(), 4u) << "the target states the count the request asked for";
    EXPECT_TRUE(target->hasColor());
    EXPECT_EQ(target->colorFormat(0), RenderTarget::ColorFormat::RGBA16F)
        << "a LIT intermediate that survives a hop to the window is linear half-float (graphics-rendering.md 2.14): "
           "8-bit linear light bands in the shadow end, which would make antialiasing a change of colour";
    EXPECT_TRUE(target->hasDepth()) << "the picture is a whole frame's drawing: it needs its own depth, not another's";
    EXPECT_FALSE(target->isDepthPromoted()) << "the copy shows COLOUR: declaring the depth unread is what keeps the picture from asking for (and paying "
                                               "for) a depth resolve it never uses";

    ASSERT_NE(picture->picturePass(), nullptr);
    ASSERT_NE(picture->presentingPass(), nullptr);
    EXPECT_EQ(picture->picturePass(), picture->passByRole(BuiltinPipeline::kMainRole)) << "the pass that draws is the picture";
    EXPECT_NE(picture->presentingPass(), picture->picturePass()) << "the window cannot be multisampled: a copy shows it";
    EXPECT_EQ(picture->presentingPass()->renderTarget(), nullptr) << "the copy draws into the window";
    EXPECT_EQ(picture->picturePass()->renderTarget(), target) << "the pass that draws into the picture owns it";

    // A mode is a per-geometry override, so it has to land on the pass with geometry - not on the copy, which
    // keeps the full-screen program it draws through.
    ASSERT_TRUE(picture->setShadingMode(ShadingMode::Flat).applied());
    ASSERT_NE(picture->picturePass()->program(), nullptr);
    ASSERT_NE(picture->presentingPass()->program(), nullptr) << "the copy draws through its own full-screen program";
    EXPECT_NE(picture->presentingPass()->program(), picture->picturePass()->program()) << "the mode did not land on the copy";

    // One sample is the old shape: the window pass IS the picture, and nothing is baked.
    options.samples    = 1;
    auto single_sample = BuiltinPipeline::build(engine, options);
    ASSERT_NE(single_sample, nullptr);
    EXPECT_TRUE(reported.empty());
    EXPECT_EQ(single_sample->target(BuiltinPipeline::kPictureTarget), nullptr);
    EXPECT_EQ(single_sample->presentingPass(), single_sample->passByRole(BuiltinPipeline::kMainRole));
}

TEST(PassChainTest, TheForwardRecipesThreePassesShareOneMultisampledPicture)
{
    // the recipe witness: with samples > 1 and both optional scenes stated, the forward picture is ONE
    // multisampled target drawn by the opaque pass, the background and the transparent content - so "this target is
    // multisampled" cannot be the answer to "nobody reads these samples again". The pixels are pinned at the device
    // level (VkMsaaTest.ASecondPassIntoOneMultisampledPictureKeepsWhatTheFirstDrew); this case pins that the shipped
    // recipe IS that shape, which is why the defect was reachable from it and not only from a hand-built frame.
    auto backend                    = vn::make_shared<MockBackend>();
    backend->capability_max_samples = 4;
    auto engine                     = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto overlay = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc options;
    options.camera      = cam;
    options.content     = content;
    options.transparent = overlay;
    // A BACKGROUND WITH NO MAP BUILDS ITS PASS DISABLED (an environment usually arrives late, see BackgroundOptions);
    // the shape question needs the pass to run, so it is switched on - what it samples is not what this case asks.
    options.background = BackgroundOptions{};
    options.samples    = 4;

    auto picture = BuiltinPipeline::build(engine, options);
    ASSERT_NE(picture, nullptr);
    ASSERT_TRUE(picture->setPassEnabled(String(BuiltinPipeline::kBackgroundRole), true).applied()) << "the background declares a pass to switch on";
    ASSERT_TRUE(picture->apply().applied());

    const sptr<RenderTarget> shared = picture->target(BuiltinPipeline::kPictureTarget);
    ASSERT_NE(shared, nullptr) << "the recipe publishes the picture it bakes";
    EXPECT_EQ(shared->samples(), 4u);

    const auto written_by = [&](const char8_t* role) {
        const sptr<RenderPass> pass = picture->passByRole(String(role));
        EXPECT_NE(pass, nullptr) << "the recipe states no pass for role " << std::string(reinterpret_cast<const char*>(role));
        return pass != nullptr ? pass->renderTarget() : nullptr;
    };
    EXPECT_EQ(written_by(BuiltinPipeline::kMainRole), shared) << "the opaque pass draws the picture";
    EXPECT_EQ(written_by(BuiltinPipeline::kBackgroundRole), shared) << "the background is the SECOND pass into the same picture";
    EXPECT_EQ(written_by(BuiltinPipeline::kTransparentRole), shared) << "and the transparent content is the THIRD";

    // ...and the frame runs them in that order into that one target (the compile's promise, not a second table).
    engine->frame();
    std::vector<const RenderTarget*> into_picture;
    for (const auto& row : engine->frameTable().passes) {
        if (row.target == shared.get()) {
            into_picture.push_back(row.target);
        }
    }
    EXPECT_EQ(into_picture.size(), std::size_t{ 3 }) << "three of the frame's passes draw into the one multisampled picture";
}

TEST(PassChainTest, ADeferredPictureRefusesToBeDrawnMultisampled)
{
    // The deferred path rasterises geometry ONCE into the G-buffer and shades in a full-screen pass, so resolving the
    // G-buffer would average computed colours rather than shade per sample. The build refuses with a reason instead of
    // drawing at another count.
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    BuiltinPipelineDesc deferred;
    deferred.camera           = cam;
    deferred.content          = content;
    deferred.path             = ShadingPath::Deferred;
    deferred.offscreen_width  = 64;
    deferred.offscreen_height = 64;
    deferred.samples          = 4;

    EXPECT_EQ(BuiltinPipeline::build(engine, deferred), nullptr) << "a deferred picture cannot shade per sample";
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported[0].code, String(u8"engine.recipe.samples_refused_on_deferred_path"));
    EXPECT_EQ(reported[0].category, DiagnosticCategory::UnsupportedRequest);
    EXPECT_NE(reported[0].message.find(u8"forward"), vn::String::npos) << "the sentence says what to build instead";

    // THE PATH IS THE ONE THE RECIPE NAMES (`B4`): a shading mode no longer changes which chain a request assembles,
    // so the same shape stated FORWARD is multisampled - the refusal is about the path, not about a style.
    reported.clear();
    deferred.path = ShadingPath::Forward;
    auto forward  = BuiltinPipeline::build(engine, deferred);
    ASSERT_NE(forward, nullptr);
    EXPECT_TRUE(reported.empty());
    EXPECT_NE(forward->target(BuiltinPipeline::kPictureTarget), nullptr) << "the forward picture was baked and is shown";
}

/**
 * @brief The builder's answer for a description and the chain's answer for the built picture are ONE rule.
 *
 * `BuiltinPipeline::canExpress(desc, mode)` is what a viewer asks BEFORE it replaces anything - asking a chain would
 * mean building it, and the build restates the view's rows. `PassChain::canExpress(mode)` is what the live chain
 * answers for a ribbon. The two read the same predicate off the same picture pass, one from the description side and
 * one from the built side, so every mode on both built pictures has to get the same answer: this test is where the
 * two answers meet again if a recipe ever grows a geometry pass on the deferred path (or loses the forward one).
 */
TEST(PassChainTest, TheBuildersModeAnswerAgreesWithTheChainItBuilds)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    const ShadingMode modes[] = { ShadingMode::Lit, ShadingMode::Flat, ShadingMode::Unlit, ShadingMode::Normals, ShadingMode::Wireframe };

    for (const ShadingPath path : { ShadingPath::Forward, ShadingPath::Deferred }) {
        BuiltinPipelineDesc options;
        options.camera           = cam;
        options.content          = content;
        options.path             = path;
        options.offscreen_width  = 64;
        options.offscreen_height = 64;

        auto built = BuiltinPipeline::build(engine, options);
        ASSERT_NE(built, nullptr) << "path " << static_cast<int>(path);

        for (const ShadingMode mode : modes) {
            EXPECT_EQ(BuiltinPipeline::canExpress(options.path, mode), built->canExpress(mode))
                << "described and built disagree about mode " << static_cast<int>(mode) << " on path " << static_cast<int>(path);
        }
        // The two answers are also the ones the pictures are documented to give: a forward picture can be styled, a
        // deferred one expresses Lit (the absent override) and nothing else.
        EXPECT_TRUE(built->canExpress(ShadingMode::Lit));
        EXPECT_EQ(built->canExpress(ShadingMode::Flat), path == ShadingPath::Forward);
    }
}

/**
 * @brief The builder's samples answer and the build it describes are ONE rule.
 *
 * A control asks `canSample` to grey the anti-aliasing button (a deferred picture cannot be multisampled); the build
 * answers the same question by refusing with `engine.recipe.samples_refused_on_deferred_path`. Three answers to one
 * fact - the ask, the build and the button - so the ask is compared with what the build actually DOES in all four
 * combinations of path and count, the way the mode ask is compared with the chain it builds.
 */
TEST(PassChainTest, TheBuildersSamplesAnswerAgreesWithTheBuildItRefuses)
{
    auto backend                    = vn::make_shared<MockBackend>();
    backend->capability_max_samples = 4;
    auto engine                     = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    EXPECT_TRUE(BuiltinPipeline::canSample(ShadingPath::Forward, 4U));
    EXPECT_TRUE(BuiltinPipeline::canSample(ShadingPath::Deferred, 1U));
    EXPECT_FALSE(BuiltinPipeline::canSample(ShadingPath::Deferred, 4U)) << "a deferred picture shades per pixel, not per sample";

    for (const ShadingPath path : { ShadingPath::Forward, ShadingPath::Deferred }) {
        BuiltinPipelineDesc options;
        options.camera           = cam;
        options.content          = content;
        options.path             = path;
        options.offscreen_width  = 64;
        options.offscreen_height = 64;

        for (const std::uint32_t samples : { 1U, 4U }) {
            options.samples                      = samples;
            const sptr<PassChain> built = BuiltinPipeline::build(engine, options);
            EXPECT_EQ(BuiltinPipeline::canSample(path, samples), built != nullptr)
                << "the ask and the build disagree about " << samples << " sample(s) on path " << static_cast<int>(path);
        }
    }
}

/**
 * @brief A style is ONE plan: the picture's mode and the rows stated beside it land together, or not at all.
 *
 * `setShadingMode` plus one `setPassEnabled` per overlay applies this chain's whole shape once per field, and a
 * refusal between two of them would leave the picture half styled - a mode nobody asked for beside an overlay that is
 * still shown. `restyle` is the one commit those fields belong to (a `ViewStyle` states exactly them), and a row the
 * chain does not state refuses the whole set rather than only itself.
 */
TEST(PassChainTest, AModeAndTheRowsBesideItAreOneStatement)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc options;
    options.camera              = cam;
    options.content             = content;
    options.gizmo.source_camera = cam;
    options.fps.enabled         = true;

    auto chain = BuiltinPipeline::build(engine, options);
    ASSERT_NE(chain, nullptr);

    const String gizmo(BuiltinPipeline::kGizmoRole);
    const String stats(BuiltinPipeline::kStatsRole);
    ASSERT_TRUE(chain->isPassEnabled(gizmo));
    ASSERT_TRUE(chain->isPassEnabled(stats));
    EXPECT_TRUE(chain->shadingMode() == ShadingMode::Lit);

    // The mode and the two overlay flags are ONE statement - what a ViewStyle states (see Viewer).
    std::vector<PassDesc> rows;
    PassDesc              gizmo_row = chain->passByRole(gizmo)->declaration();
    gizmo_row.enabled               = false;
    rows.push_back(gizmo_row);
    PassDesc stats_row = chain->passByRole(stats)->declaration();
    stats_row.enabled  = false;
    rows.push_back(stats_row);

    ASSERT_TRUE(chain->restyle(PictureStyle{ .mode = ShadingMode::Unlit }, rows).applied());
    EXPECT_TRUE(chain->shadingMode() == ShadingMode::Unlit);
    EXPECT_FALSE(chain->isPassEnabled(gizmo));
    EXPECT_FALSE(chain->isPassEnabled(stats));
    EXPECT_NE(chain->picturePass()->program(), nullptr) << "the mode landed on the pass that draws";

    // A ROW THIS CHAIN DOES NOT STATE REFUSES THE WHOLE SET: the mode does not change either, which is what "one plan"
    // means - the same all-or-nothing answer setShadingMode gives for a picture it cannot draw.
    PassDesc       foreign;
    foreign.name                  = u8"not_this_chains_pass";
    const PassDesc foreign_rows[] = { foreign };
    const ChainOutcome foreign_outcome = chain->restyle(PictureStyle{ .mode = ShadingMode::Normals }, foreign_rows);
    EXPECT_TRUE(foreign_outcome.notStated()) << "a row this chain does not state refuses the set";
    EXPECT_TRUE(chain->shadingMode() == ShadingMode::Unlit);
    EXPECT_FALSE(chain->isPassEnabled(gizmo)) << "a refused statement changes nothing";

    // The one-row case is the whole-style verb with no rows beside it (setShadingMode IS the mode-only case).
    ASSERT_TRUE(chain->restyle(PictureStyle{ .mode = ShadingMode::Wireframe }).applied());
    EXPECT_TRUE(chain->shadingMode() == ShadingMode::Wireframe);
    EXPECT_FALSE(chain->isPassEnabled(gizmo)) << "the rows stated before stay stated";

    // THE CULL SWITCH IS THE PICTURE'S GEOMETRY STATE (PassRenderState::cullMode): on states `CullMode::Back` on the
    // forward picture pass (it draws the geometry), and off RESETS the override - not `CullMode::None`, which would be
    // a second way for a view to overrule every material's `double_sided` and every StateNode's authored cull mode.
    ASSERT_TRUE(chain->restyle(PictureStyle{ .mode = ShadingMode::Wireframe, .cull_backfaces = true }).applied());
    EXPECT_TRUE(chain->style().cull_backfaces);
    EXPECT_EQ(chain->picturePass()->declaration().state.cullMode, CullMode::Back);
    // setShadingMode states the MODE ALONE: the cull override the picture pass carries survives it.
    ASSERT_TRUE(chain->setShadingMode(ShadingMode::Flat).applied());
    EXPECT_TRUE(chain->shadingMode() == ShadingMode::Flat);
    EXPECT_TRUE(chain->style().cull_backfaces) << "setShadingMode does not touch the picture's cull state";
    ASSERT_TRUE(chain->restyle(PictureStyle{ .mode = ShadingMode::Flat }).applied());
    EXPECT_FALSE(chain->style().cull_backfaces);
    EXPECT_FALSE(chain->picturePass()->declaration().state.cullMode.has_value()) << "off resets the override; it is not CullMode::None";
}

/**
 * @brief The cull switch on a full-screen picture lands on the geometry passes and leaves the picture program alone.
 *
 * A deferred picture's picture pass (`deferred_lighting`) is a Fullscreen pass that draws one generated triangle
 * through the program its declaration names - that program is its ONLY shading, not a per-geometry mode override.
 * `restyle(Lit)` must therefore leave the picture row unchanged (clearing the program is how `Lit` clears a Scene
 * pass' override, and doing it here leaves the pass with nothing to draw), while the cull switch lands on the
 * chain's geometry pass (the G-buffer) - the pass that rasterises the content.
 */
TEST(PassChainTest, ACullSwitchOnAFullScreenPictureCullsTheGeometryAndKeepsThePictureProgram)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc options;
    options.path    = ShadingPath::Deferred;
    options.camera  = cam;
    options.content = content;

    auto chain = BuiltinPipeline::build(engine, options);
    ASSERT_NE(chain, nullptr);

    const sptr<RenderPass> picture = chain->picturePass();
    ASSERT_NE(picture, nullptr);
    ASSERT_TRUE(picture->declaration().kind == DrawKind::Fullscreen);
    const auto program_before = picture->program();
    ASSERT_NE(program_before, nullptr) << "the lighting pass draws through its full-screen program";
    const sptr<RenderPass> gbuffer = engine->pass(String(u8"gbuffer"));
    ASSERT_NE(gbuffer, nullptr);
    ASSERT_TRUE(gbuffer->declaration().kind == DrawKind::Scene);
    EXPECT_FALSE(chain->style().cull_backfaces);
    EXPECT_FALSE(gbuffer->declaration().state.cullMode.has_value());

    ASSERT_TRUE(chain->restyle(PictureStyle{ .mode = ShadingMode::Lit, .cull_backfaces = true }).applied());
    EXPECT_TRUE(chain->style().cull_backfaces) << "the cull switch reads on from the geometry pass";
    EXPECT_EQ(gbuffer->declaration().state.cullMode, CullMode::Back) << "the cull switch lands on the geometry pass";
    EXPECT_EQ(picture->program(), program_before) << "a full-screen picture has no mode override to clear";
    EXPECT_FALSE(picture->declaration().state.cullMode.has_value()) << "a full-screen pass never carries a cull override";
    EXPECT_EQ(chain->shadingMode(), ShadingMode::Lit);

    ASSERT_TRUE(chain->restyle(PictureStyle{ .mode = ShadingMode::Lit }).applied());
    EXPECT_FALSE(chain->style().cull_backfaces);
    EXPECT_FALSE(gbuffer->declaration().state.cullMode.has_value()) << "off resets the override; it is not CullMode::None";
    EXPECT_EQ(picture->program(), program_before);
}

/**
 * @brief The picture's background colour is the clear colour of the pass that clears the picture's empty pixels.
 *
 * Both built-in recipes own one: the forward main pass, or the deferred lighting pass - including the composite form
 * where a separate present copy shows the lighting result, so the style has to land on the lighting pass rather than
 * on the copy. `setShadingMode` is the mode-alone verb and leaves the background alone.
 */
TEST(PassChainTest, ABackgroundStyleClearsThePicturePassOfBothRecipes)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto overlay = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    const Colorf default_background = PictureStyle{}.background;
    const Colorf light_background   = Color(245, 245, 245).toLinear();
    const Colorf deferred_background = Color(30, 80, 160).toLinear();

    BuiltinPipelineDesc forward;
    forward.camera  = cam;
    forward.content = content;
    const auto forward_chain = BuiltinPipeline::build(engine, forward);
    ASSERT_NE(forward_chain, nullptr);
    EXPECT_EQ(forward_chain->style().background, default_background);
    ASSERT_TRUE(forward_chain->restyle(PictureStyle{ .background = light_background }).applied());
    EXPECT_EQ(forward_chain->style().background, light_background);
    EXPECT_EQ(forward_chain->picturePass()->clearColor(0), light_background);
    EXPECT_TRUE(forward_chain->picturePass()->isClearEnabled());
    ASSERT_TRUE(forward_chain->setShadingMode(ShadingMode::Flat).applied());
    EXPECT_EQ(forward_chain->style().background, light_background) << "the mode-alone verb leaves the background alone";

    BuiltinPipelineDesc deferred;
    deferred.path    = ShadingPath::Deferred;
    deferred.camera  = cam;
    deferred.content = content;
    const auto deferred_chain = BuiltinPipeline::build(engine, deferred);
    ASSERT_NE(deferred_chain, nullptr);
    EXPECT_EQ(deferred_chain->style().background, default_background);
    ASSERT_TRUE(deferred_chain->restyle(PictureStyle{ .background = deferred_background }).applied());
    EXPECT_EQ(deferred_chain->style().background, deferred_background);
    EXPECT_EQ(deferred_chain->picturePass()->clearColor(0), deferred_background);

    BuiltinPipelineDesc composite = deferred;
    composite.transparent         = overlay;
    const auto composite_chain    = BuiltinPipeline::build(engine, composite);
    ASSERT_NE(composite_chain, nullptr);
    ASSERT_NE(composite_chain->picturePass(), nullptr);
    EXPECT_EQ(composite_chain->picturePass()->declaration().name, String(u8"deferred_lighting"));
    EXPECT_NE(composite_chain->picturePass(), composite_chain->presentingPass());
    ASSERT_TRUE(composite_chain->restyle(PictureStyle{ .background = light_background }).applied());
    EXPECT_EQ(composite_chain->picturePass()->clearColor(0), light_background);
    EXPECT_EQ(composite_chain->style().background, light_background);
}

TEST(PassChainTest, ASampleCountAboveTheDeviceLimitRefusesTheBuild)
{
    // ASK BEFORE ASKING IT TO BUILD: a count above the limit the device states is refused here, once, carrying the pair
    // a host acts on - instead of leaving a chain whose picture target the device refuses on every frame.
    auto backend                    = vn::make_shared<MockBackend>();
    backend->capability_max_samples = 2;
    auto engine                     = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;
    options.samples = 4;

    EXPECT_EQ(BuiltinPipeline::build(engine, options), nullptr);
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported[0].code, String(u8"engine.recipe.samples_above_limit"));
    EXPECT_EQ(reported[0].category, DiagnosticCategory::UnsupportedRequest);
    ASSERT_TRUE(reported[0].limit.has_value()) << "a report about a limit carries the numbers a host acts on";
    EXPECT_EQ(reported[0].limit->requested, 4u);
    EXPECT_EQ(reported[0].limit->supported, 2u);

    // The count the device DOES offer builds (the refusal is about the pair, not about multisampling as such).
    reported.clear();
    options.samples = 2;
    ASSERT_NE(BuiltinPipeline::build(engine, options), nullptr);
    EXPECT_TRUE(reported.empty());
}

TEST(PassChainTest, AnOffscreenShapeAboveTheDeviceLimitsRefusesTheBuild)
{
    // ONE RULE FOR BOTH TERMS: the sample count and the extent answer the same question - "can this device build what I
    // am about to bake" - so both are refused at BUILD time, each with its own code and its own requested / supported
    // pair. A build that pre-checked one field and left the other to the device would make the rule a property of the
    // field, and the host would get a chain whose target is refused on every frame instead of an answer.
    auto backend                          = vn::make_shared<MockBackend>();
    backend->capability_max_samples       = 2;
    backend->capability_max_target_extent = 512;
    auto engine                           = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    BuiltinPipelineDesc options;
    options.camera           = cam;
    options.content          = content;
    options.path             = ShadingPath::Deferred;
    options.offscreen_width  = 1024;
    options.offscreen_height = 1024;

    EXPECT_EQ(BuiltinPipeline::build(engine, options), nullptr) << "the G-buffer and composite cannot exist at this size";
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported[0].code, String(u8"engine.recipe.extent_above_limit"));
    EXPECT_EQ(reported[0].category, DiagnosticCategory::UnsupportedRequest);
    ASSERT_TRUE(reported[0].limit.has_value()) << "a report about a limit carries the numbers a host acts on";
    EXPECT_EQ(reported[0].limit->requested, 1024u);
    EXPECT_EQ(reported[0].limit->supported, 512u);

    // Inside the ceiling the same request builds: the refusal is about the pair, not about off-screen pictures.
    reported.clear();
    options.offscreen_width  = 512;
    options.offscreen_height = 512;
    ASSERT_NE(BuiltinPipeline::build(engine, options), nullptr);
    EXPECT_TRUE(reported.empty());
}

TEST(PassChainTest, AShadowPassFollowsTheRecipeAndNotTheShadingMode)
{
    // `B4`: the pass set is decided by RECIPE fields only. Whether the map has a READER is a style question, which the
    // chain answers without re-assembling the picture (a chain styled Unlit keeps the pass its recipe declared, and
    // renders the map for nothing until it is styled back). The alternative - letting the mode decide the pass set -
    // is what made a style field structural and needed the `effectivePath` repair.
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    auto sun = Light::createDirectional();
    sun->setCastShadow(true);
    content->addLight(sun);

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;

    auto lit = BuiltinPipeline::build(engine, options);
    ASSERT_NE(lit, nullptr);
    EXPECT_NE(lit->passByRole(BuiltinPipeline::kShadowRole), nullptr);
    EXPECT_TRUE(reported.empty());

    // THE RECIPE FIELD IS THE ONE THAT DECIDES: switched off, no pass is built and there is no gap to report.
    reported.clear();
    options.shadows = false;
    auto unshadowed = BuiltinPipeline::build(engine, options);
    ASSERT_NE(unshadowed, nullptr);
    EXPECT_EQ(unshadowed->passByRole(BuiltinPipeline::kShadowRole), nullptr) << "the picture switched its own shadows off";
    EXPECT_TRUE(reported.empty()) << "a request the picture honours is not a gap";
}

TEST(PassChainTest, ABlendedPassShadesWithTheSameMapAsTheOpaqueContent)
{
    // The map is an INPUT of the passes that shade with it, and transparent content is lit by the same forward program:
    // a pane standing in the opaque scene's shadow has to be dimmed by it. The block switches itself off when the map's
    // light is not one of the blended scene's (the backend matches it by identity), so declaring the input is safe for
    // a transparent scene with lights of its own - and required for one that shares the sun.
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto blended = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    auto sun = Light::createDirectional();
    sun->setCastShadow(true);
    content->addLight(sun);
    blended->addLight(sun); // one picture, one sun: the same light object lights both scenes

    BuiltinPipelineDesc options;
    options.camera      = cam;
    options.content     = content;
    options.transparent = blended;

    auto forward = BuiltinPipeline::build(engine, options);
    ASSERT_NE(forward, nullptr);
    const sptr<RenderPass> forward_shadow = forward->passByRole(BuiltinPipeline::kShadowRole);
    ASSERT_NE(forward_shadow, nullptr);
    const RenderTarget* const map = forward_shadow->renderTarget();
    ASSERT_NE(map, nullptr) << "the shadow pass draws the map the others sample";
    const sptr<RenderPass> forward_blend = forward->passByRole(BuiltinPipeline::kTransparentRole);
    ASSERT_NE(forward_blend, nullptr);
    ASSERT_EQ(forward_blend->declaration().inputs.size(), 1u) << "the blended pass declares the map it shades with";
    EXPECT_EQ(forward_blend->declaration().inputs.front().target(), map) << "the same map, not a second one";

    // The same statement on the deferred recipe's composite, where the blended pass draws over the lit result.
    options.path             = ShadingPath::Deferred;
    options.offscreen_width  = 64;
    options.offscreen_height = 64;
    auto deferred            = BuiltinPipeline::build(engine, options);
    ASSERT_NE(deferred, nullptr);
    const sptr<RenderPass> deferred_shadow = deferred->passByRole(BuiltinPipeline::kShadowRole);
    ASSERT_NE(deferred_shadow, nullptr);
    const sptr<RenderPass> deferred_blend = deferred->passByRole(BuiltinPipeline::kTransparentRole);
    ASSERT_NE(deferred_blend, nullptr);
    ASSERT_EQ(deferred_blend->declaration().inputs.size(), 1u);
    EXPECT_EQ(deferred_blend->declaration().inputs.front().target(), deferred_shadow->renderTarget());
}

/**
 * @brief The deferred path BUILDS the shadow an isCastingShadow light asks for.
 *
 * The pixel proof lives in the DEVICE suites (`VkShadowTest`, and the shadow parity case) - only a GPU
 * can tell a shadow from a dark pixel - so this one pins the STRUCTURE the pixels then depend on: the
 * frame opens with a pass drawing
 * into a depth-only target at the light's resolution, whose depth stays sampleable, which states
 * the SDK's ONE light-camera derivation for that light and that content, and which is drawn
 * through an ORTHOGRAPHIC camera that is not the view camera. A shadow pass that renders through
 * the view camera, or that leaves its matrix to the identity, looks exactly like this one until
 * the picture is examined.
 *
 * It also pins that the lighting pass' declared input is RESOLVED (the engine reports a pass that
 * reads what no pass produced), which is the wire the map travels on.
 */
TEST(PassChainTest, ARequestedShadowIsBuiltOnTheDeferredPath)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    auto sun = Light::createDirectional(Vec3d(0.0, -1.0, 0.0));
    sun->setCastShadow(true);
    sun->setShadowResolution(64);
    content->addLight(sun);

    BuiltinPipelineDesc opts;
    opts.camera           = cam;
    opts.content          = content;
    opts.path             = ShadingPath::Deferred;
    opts.offscreen_width  = 32;
    opts.offscreen_height = 32;
    // The handle is HELD: dropping it unregisters its passes (PassChain's RAII), so a test that
    // measured a dropped chain would measure an empty frame.
    auto pipeline         = BuiltinPipeline::build(engine, opts);
    ASSERT_NE(pipeline, nullptr);
    ASSERT_EQ(engine->passCount(), 3u) << "shadow + G-buffer + lighting (which IS the window pass "
                                          "while nothing is composited over it)";

    backend->target_history.clear();
    backend->render_cameras.clear();
    const std::size_t problems_before = engine->diagnosticCount();
    (void)content->publish(); // the host's verb (see Scene::publish)
    engine->frame();

    ASSERT_GE(backend->target_history.size(), 2u);
    RenderTarget* shadow = backend->target_history.front();
    ASSERT_NE(shadow, nullptr);
    EXPECT_TRUE(shadow->hasDepth());
    EXPECT_FALSE(shadow->hasColor()) << "a shadow map carries depth, not a picture";
    EXPECT_EQ(shadow->width(), 64) << "the map is the side length the light asked for";
    EXPECT_EQ(shadow->height(), 64);
    EXPECT_TRUE(shadow->isDepthPromoted()) << "the lighting samples this depth, so the pass may not preserve it";

    // The stated matrix IS the one derivation, for this light and this content.
    auto        light_camera = vn::make_shared<Camera>();
    const Mat4d expected     = directionalShadowMatrix(*sun, content->boundingBox(), *light_camera);
    ASSERT_TRUE(shadow->producerViewProjection().has_value());
    const Mat4d stated       = *shadow->producerViewProjection();
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            EXPECT_DOUBLE_EQ(stated(r, c), expected(r, c)) << "at (" << r << ", " << c << ")";
        }
    }

    // ...and the pass drew the content through an orthographic camera that is not the view camera.
    ASSERT_FALSE(backend->render_cameras.empty());
    const CameraSnapshot shadow_camera = backend->render_cameras.front();
    ASSERT_TRUE(shadow_camera.present);
    EXPECT_FALSE(shadow_camera.view.isEqual(cam->viewMatrix(), 1e-12)) << "the shadow pass looks along the light, not through the view";
    EXPECT_FALSE(shadow_camera.projection.isEqual(cam->projectionMatrix(), 1e-12)) << "and projects the light's own, orthographic frame";

    // WHAT THE PASS MAY OCCLUDE WITH: a depth map holds one DISTANCE per texel, so the chain states the sort's opaque
    // answer as the pass' selection - and every colour pass keeps the full set. Reading it from the frame table is what
    // makes "why does a blended leaf cast nothing" a fact a host can look up instead of a rule nobody wrote down.
    bool saw_shadow_row = false;
    for (const PassRow& row : engine->frameTable().passes) {
        if (row.name == String(u8"shadow")) {
            saw_shadow_row = true;
            EXPECT_EQ(row.selection, PassSelection::Opaque) << "the shadow pass must record only what can occlude";
        }
        else {
            EXPECT_EQ(row.selection, PassSelection::All) << "a colour pass draws everything its view collects";
        }
    }
    EXPECT_TRUE(saw_shadow_row) << "the chain built no shadow pass to inspect";
    EXPECT_NE(engine->frameTable().describe().find(u8"selection=opaque"), vn::String::npos) << "the table text must say what the pass narrowed itself to";

    // The map reached the lighting: a declared input nothing produced is reported by the engine.
    EXPECT_EQ(engine->diagnosticCount(), problems_before);
}

/**
 * @brief The forward path builds the SAME shadow, and hands it to its content pass.
 *
 * The structural sibling of the deferred test above, and the reason it exists separately is the
 * hand-off: a forward chain has no G-buffer and no fullscreen program, so the map travels as a
 * declared INPUT of the content pass itself (the pass that draws into the window), which is what
 * makes the backend bind it into the content set's shadow binding. A forward path that built the
 * pass but forgot the declaration would look complete here and shade an unshadowed picture on the
 * GPU - the one failure the device pixel gate (`VkShadowTest`) exists to catch.
 */
TEST(PassChainTest, ARequestedShadowIsBuiltOnTheForwardPathToo)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    auto sun = Light::createDirectional(Vec3d(0.0, -1.0, 0.0));
    sun->setCastShadow(true);
    sun->setShadowResolution(64);
    content->addLight(sun);

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;
    auto pipeline   = BuiltinPipeline::build(engine, options);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 2u) << "shadow + the content pass (which IS the window pass)";

    backend->target_history.clear();
    backend->render_cameras.clear();
    const std::size_t problems_before = engine->diagnosticCount();
    (void)content->publish(); // the host's verb (see Scene::publish)
    engine->frame();

    // The frame OPENS with the shadow: it must be recorded before the pass that samples it.
    ASSERT_GE(backend->target_history.size(), 2u);
    RenderTarget* shadow = backend->target_history.front();
    ASSERT_NE(shadow, nullptr);
    EXPECT_TRUE(shadow->hasDepth());
    EXPECT_FALSE(shadow->hasColor());
    EXPECT_EQ(shadow->width(), 64);
    EXPECT_TRUE(shadow->isDepthPromoted());
    EXPECT_EQ(backend->target_history[1], nullptr) << "the content pass presents to the window";

    // The one derivation, and an orthographic camera that is not the view camera (see the deferred
    // test: the same assertions, because it is the same pass builder).
    auto        light_camera = vn::make_shared<Camera>();
    const Mat4d expected     = directionalShadowMatrix(*sun, content->boundingBox(), *light_camera);
    ASSERT_TRUE(shadow->producerViewProjection().has_value());
    const Mat4d stated       = *shadow->producerViewProjection();
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            EXPECT_DOUBLE_EQ(stated(r, c), expected(r, c)) << "at (" << r << ", " << c << ")";
        }
    }
    ASSERT_FALSE(backend->render_cameras.empty());
    ASSERT_TRUE(backend->render_cameras.front().present);
    EXPECT_FALSE(backend->render_cameras.front().view.isEqual(cam->viewMatrix(), 1e-12)) << "the light's view, not the picture's";
    EXPECT_FALSE(backend->render_cameras.front().projection.isEqual(cam->projectionMatrix(), 1e-12)) << "and its orthographic frame";

    // The hand-off: the content pass no longer declares an input nothing produced. Without that
    // declaration the engine reports it here, which is exactly the failure this test is about.
    EXPECT_EQ(engine->diagnosticCount(), problems_before);
}

TEST(PassChainTest, ASpotCasterIsBuiltAsOnePerspectiveShadowMap)
{
    // Same SINGLE-caster rule as a directional sun, different light camera: the map is stated with the spot's
    // perspective fit, the pass draws through a PERSPECTIVE camera, and nothing about the shading changes - a matrix
    // is a matrix (see ShaderAbi's VineShadowBlock). A point caster is still reported rather than built (backlog S6).
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    auto spot = Light::createSpot(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, -1.0), 10.0, 20.0, 50.0F);
    spot->setCastShadow(true);
    spot->setShadowResolution(64);
    content->addLight(spot);

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;
    auto pipeline   = BuiltinPipeline::build(engine, options);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 2u) << "shadow + the content pass (which IS the window pass)";

    backend->target_history.clear();
    backend->render_cameras.clear();
    const std::size_t problems_before = engine->diagnosticCount();
    (void)content->publish(); // the host's verb (see Scene::publish)
    engine->frame();

    ASSERT_GE(backend->target_history.size(), 2u);
    RenderTarget* shadow = backend->target_history.front();
    ASSERT_NE(shadow, nullptr);
    EXPECT_TRUE(shadow->hasDepth());
    EXPECT_FALSE(shadow->hasColor());
    EXPECT_EQ(shadow->width(), 64) << "the map is the side length the spot asked for";
    EXPECT_TRUE(shadow->isDepthPromoted());

    auto        light_camera = vn::make_shared<Camera>();
    const Mat4d expected     = spotShadowMatrix(*spot, content->boundingBox(), *light_camera);
    ASSERT_TRUE(shadow->producerViewProjection().has_value());
    const Mat4d stated       = *shadow->producerViewProjection();
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            EXPECT_DOUBLE_EQ(stated(r, c), expected(r, c)) << "at (" << r << ", " << c << ")";
        }
    }

    ASSERT_FALSE(backend->render_cameras.empty());
    ASSERT_TRUE(backend->render_cameras.front().present);
    EXPECT_FALSE(backend->render_cameras.front().view.isEqual(cam->viewMatrix(), 1e-12)) << "the shadow pass looks along the spot, not through the view";
    EXPECT_FALSE(backend->render_cameras.front().projection.isEqual(cam->projectionMatrix(), 1e-12))
        << "the spot's map is drawn through its cone, not an orthographic box";
    EXPECT_EQ(engine->diagnosticCount(), problems_before) << "one caster, one pass: nothing requested is left unbuilt";
}

TEST(PassChainTest, ASpotWiderThanTheShadowMapStaysLitAndReportsNoShadow)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    auto spot = Light::createSpot(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, -1.0), 30.0, 90.0, 50.0F);
    ASSERT_DOUBLE_EQ(spot->outerConeAngle(), 90.0) << "the light keeps the glTF-legal hemisphere";
    spot->setCastShadow(true);
    spot->setShadowResolution(64);
    content->addLight(spot);

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;
    auto pipeline   = BuiltinPipeline::build(engine, options);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 1u) << "the content pass only: one perspective map cannot cover a 90-degree spot";

    bool reported_wide = false;
    for (const RenderDiagnostic& diagnostic : reported) {
        if (diagnostic.code == u8"engine.shadow.not_built" && diagnostic.message.find(u8"spot") != String::npos) {
            reported_wide = true;
        }
    }
    EXPECT_TRUE(reported_wide) << "the unshadowed spot is reported rather than silently narrowed";
}

TEST(PassChainTest, DeferredPresetBuildsGbufferAndLightingPasses)
{
    auto engine     = vn::make_shared<RenderEngine>();
    auto content    = vn::make_shared<Scene>();
    auto cam        = vn::make_shared<Camera>();
    auto gbuf_prog  = vn::make_shared<ShaderProgram>();
    auto light_prog = vn::make_shared<ShaderProgram>();

    BuiltinPipelineDesc opts;
    opts.camera           = cam;
    opts.content          = content;
    opts.path             = ShadingPath::Deferred;
    opts.offscreen_width  = 640;
    opts.offscreen_height = 360;
    opts.gbuffer_program  = gbuf_prog;
    opts.lighting_program = light_prog;

    auto pipeline = BuiltinPipeline::build(engine, opts);

    ASSERT_NE(pipeline, nullptr);
    // G-buffer (order < 0) + fullscreen lighting window pass (order 0).
    EXPECT_EQ(engine->passCount(), 2u);
    // The lighting pass presents the view camera, so a host that declares it owns the surface's presentation
    // (RenderArea) - no second forward window pass beside it.
    EXPECT_TRUE(drawsToWindow(pipeline->presentingPass(), cam));

    const sptr<RenderPass> window = pipeline->presentingPass();
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(window->camera(), cam.get());
    EXPECT_EQ(window->renderTarget(), nullptr);

    // The G-buffer pass draws the content THROUGH the G-buffer program, and it is a SCENE pass: the program
    // rides on that pass' `program` field (ONE field with two readings by kind: a Scene pass's program is the
    // per-command override, a full-screen pass's program is the one it draws through).
    const FrameTable plan = engine->frameTable();
    ASSERT_EQ(plan.passes.size(), 2U);
    const RenderPass* const geometry_pass = plan.passes.front().pass;
    ASSERT_NE(geometry_pass, nullptr);
    EXPECT_EQ(plan.passes.front().order, -40) << "几何 pass 在光照之前";
    EXPECT_EQ(geometry_pass->program(), gbuf_prog.get()) << "G-buffer 那条 pass 必须带着 MRT 的几何程序";
    EXPECT_EQ(window->program(), light_prog.get()) << "lighting 是 fullscreen pass：程序在它自己的 program 字段上";

    const sptr<RenderTarget> gbuffer = pipeline->target(BuiltinPipeline::kGBufferTarget);
    ASSERT_NE(gbuffer, nullptr);
    EXPECT_EQ(gbuffer->width(), 640);
    EXPECT_EQ(gbuffer->height(), 360);
    EXPECT_TRUE(gbuffer->hasColor());
    EXPECT_TRUE(gbuffer->hasDepth());
    EXPECT_EQ(gbuffer->colorCount(), 4) << "延迟预设的 G-buffer 是四张彩色附件（见 defaultGbufferTarget）";

    // Creator-maintained sizing: the handle resizes the G-buffer target (a ratio of 1 keeps the surface
    // size and the target size the same number; the space split itself is pinned by
    // ResizeMapsOneSurfaceSizeIntoTheSpaceEachConsumerNeeds).
    pipeline->resize(1280, 720, 1.0);
    EXPECT_EQ(gbuffer->width(), 1280);
    EXPECT_EQ(gbuffer->height(), 720);
}

/**
 * @brief The light camera frames the content, and there is exactly one derivation of it.
 *
 * The shadow pass renders through this camera and the target STATES its view-projection, so the two
 * cannot disagree about where the light was — which is why the function is public rather than a
 * private helper the shadow pass happens to share: a host (or a test) that builds its own shadow
 * pass has to get the SAME camera, and re-deriving one is the failure mode this pins.
 */
TEST(PassChainTest, TheDirectionalShadowCameraFramesTheContentFromTheLightSide)
{
    auto sun = Light::createDirectional(vn::math::Vec3d(0.0, 0.0, -1.0));
    sun->setName(u8"sun");

    // A box that is not at the origin: the window has to follow the content, not the world.
    const vn::geom::spatial::Aabb<double> bounds(vn::math::Point3<double>(4.0, 2.0, 0.0), vn::math::Point3<double>(6.0, 4.0, 2.0));

    auto                  camera          = vn::make_shared<Camera>();
    const vn::math::Mat4d view_projection = directionalShadowMatrix(*sun, bounds, *camera);

    // Every corner of the box lands inside the clip volume (the map has to cover the casters), and it
    // is the ORTHO window that puts it there — the shading maps fragments through this same matrix.
    for (const auto& corner : { vn::math::Point3<double>(4.0, 2.0, 0.0),
                                vn::math::Point3<double>(4.0, 4.0, 2.0),
                                vn::math::Point3<double>(6.0, 2.0, 2.0),
                                vn::math::Point3<double>(6.0, 4.0, 0.0) })
    {
        const vn::math::Point3<double> ndc = view_projection * corner;
        EXPECT_GE(ndc.x, -1.0);
        EXPECT_LE(ndc.x, 1.0);
        EXPECT_GE(ndc.y, -1.0);
        EXPECT_LE(ndc.y, 1.0);
        EXPECT_GE(ndc.z, -1.0) << "the content sits inside the depth range, not clipped away";
        EXPECT_LE(ndc.z, 1.0);
    }
    // ...and the eye sits on the side the light comes FROM (the light shines along its direction).
    const vn::math::Vec3d eye = camera->eye();
    EXPECT_NEAR(eye.x, 5.0, 1e-9) << "the eye is centred on the content, so the window is symmetric";
    EXPECT_NEAR(eye.y, 3.0, 1e-9);
    EXPECT_GT(eye.z, 2.0) << "with a -z sun the light camera looks from +z";
}

TEST(PassChainTest, TheSpotShadowCameraFramesTheConeFromTheLightsPosition)
{
    // A spot is not a direction: the light camera sits AT the light and its frustum is the cone. The bounds (ten
    // units in front of it) must land inside, and a point well off the cone's axis must land OUTSIDE - the map
    // covers the cone, not the world (outside the cone the light is already at zero strength).
    auto spot = Light::createSpot(vn::math::Vec3d(0.0, 0.0, 10.0), vn::math::Vec3d(0.0, 0.0, -1.0), 10.0, 20.0, 50.0F);
    const vn::geom::spatial::Aabb<double> bounds(vn::math::Point3<double>(-1.0, -1.0, -1.0), vn::math::Point3<double>(1.0, 1.0, 1.0));

    auto                  camera          = vn::make_shared<Camera>();
    const vn::math::Mat4d view_projection = spotShadowMatrix(*spot, bounds, *camera);

    EXPECT_EQ(camera->projectionType(), Camera::ProjectionType::Perspective) << "a spot is a cone, not a box";
    const vn::math::Vec3d eye = camera->eye();
    EXPECT_NEAR(eye.x, 0.0, 1e-9);
    EXPECT_NEAR(eye.y, 0.0, 1e-9);
    EXPECT_NEAR(eye.z, 10.0, 1e-9) << "the eye IS the light's position";

    for (const auto& corner : { vn::math::Point3<double>(-1.0, -1.0, -1.0),
                                vn::math::Point3<double>(-1.0, 1.0, 1.0),
                                vn::math::Point3<double>(1.0, -1.0, 1.0),
                                vn::math::Point3<double>(1.0, 1.0, -1.0) })
    {
        const vn::math::Point3<double> ndc = view_projection * corner;
        EXPECT_GE(ndc.x, -1.0) << "the content is inside the cone at this distance";
        EXPECT_LE(ndc.x, 1.0);
        EXPECT_GE(ndc.y, -1.0);
        EXPECT_LE(ndc.y, 1.0);
        EXPECT_GE(ndc.z, -1.0) << "and inside the light's depth range";
        EXPECT_LE(ndc.z, 1.0);
    }

    // Eight units off the axis at ten units away is ~39 degrees: outside the 20 degree cone (plus its margin).
    const vn::math::Point3<double> off_axis = view_projection * vn::math::Point3<double>(8.0, 0.0, 0.0);
    EXPECT_GT(std::abs(off_axis.x), 1.0) << "a fragment outside the cone is outside the map";

    // Depth is MONOTONIC along the light: nearer content has the smaller clip z (the SDK's -1 near, +1 far).
    const vn::math::Point3<double> near_point = view_projection * vn::math::Point3<double>(0.0, 0.0, 8.0);
    const vn::math::Point3<double> far_point  = view_projection * vn::math::Point3<double>(0.0, 0.0, -5.0);
    EXPECT_LT(near_point.z, far_point.z) << "2 units away is nearer than 15";
}

/**
 * @brief: the lit cone and the shadowed cone are ONE rule (`kMaxSpotConeDegrees`).
 *
 * A spot asking for 88 degrees is clamped to the ceiling, and the map covers the whole lit cone - its edge may sit AT
 * the light's zero-strength edge, never inside a lit ring. Before the fix the light kept its 88 degrees while the fit
 * clamped to 85, so the ring between 85 and 88 was lit by a light that could never receive a shadow.
 */
TEST(PassChainTest, ASpotAtTheShadowCeilingIsAConeItsShadowCameraCovers)
{
    auto spot = Light::createSpot(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, -1.0), 30.0, vn::graphics::kMaxSpotShadowConeDegrees, 50.0F);
    ASSERT_DOUBLE_EQ(spot->outerConeAngle(), vn::graphics::kMaxSpotShadowConeDegrees) << "the perspective map covers this cone";

    // A receiver just inside the light's OWN cone, ten units in front of it: the edge is at tan(outer) * 10.
    const double outer_radians = spot->outerConeAngle() * 3.14159265358979323846 / 180.0;
    const double edge_offset   = 10.0 * std::tan(outer_radians) * 0.999;
    const vn::geom::spatial::Aabb<double> bounds(vn::math::Point3<double>(-0.01, -0.01, -0.01),
                                                 vn::math::Point3<double>(0.01, 0.01, 0.01));
    auto                  camera          = vn::make_shared<Camera>();
    const vn::math::Mat4d view_projection = spotShadowMatrix(*spot, bounds, *camera);

    const vn::math::Point3<double> inside = view_projection * vn::math::Point3<double>(0.0, edge_offset, 0.0);
    EXPECT_LE(std::abs(inside.x), 1.0) << "the widest lit angle lies inside the shadow map";
    EXPECT_LE(std::abs(inside.y), 1.0) << "the widest lit angle lies inside the shadow map";

    // A valid glTF cone of 90 degrees stays a light; it is only the single perspective shadow map that cannot cover it.
    auto wider = Light::createSpot(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, -1.0), 30.0, 90.0, 50.0F);
    EXPECT_DOUBLE_EQ(wider->outerConeAngle(), vn::graphics::kMaxSpotConeDegrees) << "a hemisphere is a legal light";
    EXPECT_THROW((void)spotShadowMatrix(*wider, bounds, *camera), std::invalid_argument)
        << "one perspective map cannot cover a hemisphere";
}

/**
 * @brief A pass' declared inputs reach the backend, resolved and in declaration order.
 *
 * This is the wire an effect reads what an earlier pass wrote through (a shadow map, a screen-space
 * occlusion buffer): the pass states WHAT it reads and the engine hands the resolved targets to the
 * backend, which binds them where its shader's ABI says. A pass that declares nothing announces an
 * empty list rather than skipping the call, so a backend can never keep a stale one from the pass
 * before.
 */
TEST(PassChainTest, DeclaredPassInputsReachTheBackend)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize()) << "a frame runs nothing until the engine is initialized";

    BuiltinPipelineDesc options;
    options.camera  = cam;
    options.content = content;
    ASSERT_NE(BuiltinPipeline::build(engine, options), nullptr);

    // The G-buffer of a deferred chain is a target a later pass can declare; here it stands in
    // for any producer's output.
    auto produced = vn::make_shared<RenderTarget>();
    produced->setName(u8"Produced");
    produced->setSize(64, 64);
    engine->publish(u8"Produced", produced);

    // A producer that does not RUN this frame: the name is stated (a plan naming an input nobody publishes is refused,
    // see PlanTest), and the compile is what reports that nothing produced it this frame.
    PassDesc idle_desc;
    idle_desc.name        = u8"idle";
    idle_desc.output      = Output::nameOnly(u8"NothingPublishesThis");
    idle_desc.enabled     = false;
    (void)vn::test::applyPassForTest(engine, std::move(idle_desc), -1);

    PassDesc consumer_desc;
    consumer_desc.camera = cam;
    consumer_desc.inputs = { ImageInput::byName(u8"Produced"), ImageInput::byName(u8"NothingPublishesThis") };
    (void)vn::test::applyPassForTest(engine, std::move(consumer_desc), 1);

    engine->frame();

    ASSERT_GE(backend->pass_input_sets, 1);
    ASSERT_NE(backend->last_pass_inputs.size(), 0u) << "the last pass declared two inputs";
    // Resolved in declaration order, null where nothing produced them: a pass learns what is
    // missing from the same list it reads what is there.
    ASSERT_EQ(backend->last_pass_inputs.size(), 2u);
    EXPECT_EQ(backend->last_pass_inputs[0].target, produced.get());
    EXPECT_EQ(backend->last_pass_inputs[1].kind, vn::graphics::ImageSource::Kind::None);
}

/**
 * @brief An imported texture is an input like any other, in the same ordered list as a produced target.
 *
 * The two kinds travel in ONE ordered list (see .ai/design/graphics-rendering.md): the texture has no
 * producer, so it adds no wiring rule and no schedule edge, while a produced target keeps the rules it had.
 * A content pass is the kind that binds imported textures today; the full-screen ABI is source + shadow map
 * only, and the engine reports a FullscreenPass that declares one.
 */
TEST(PassChainTest, AnImportedTextureIsAnInputInDeclarationOrder)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto camera  = vn::make_shared<Camera>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize()) << "a frame runs nothing until the engine is initialized";

    auto source = vn::make_shared<RenderTarget>();
    source->setSize(64, 64);
    source->attachColor(RenderTarget::ColorFormat::RGBA8);
    const sptr<Texture2D> texture = vn::make_shared<Texture2D>(4, 4, PixelFormat::Rgba8Unorm);

    PassDesc producer;
    producer.name    = u8"producer";
    producer.kind    = DrawKind::Scene;
    producer.camera  = camera;
    producer.content = vn::make_shared<Scene>();
    producer.target  = vn::graphics::Target::explicitTarget(source);
    vn::test::registerPassForTest(engine, producer);

    // The state belongs to the INPUT: a content pass may read this texture with point/clamp while another
    // declaration (or another pass) reads it with the backend default.
    Sampler point_clamp;
    point_clamp.min_filter  = Sampler::Filter::Nearest;
    point_clamp.mag_filter  = Sampler::Filter::Nearest;
    point_clamp.mipmap_mode = Sampler::MipmapMode::Nearest;
    point_clamp.address_u   = Sampler::AddressMode::ClampToEdge;
    point_clamp.address_v   = Sampler::AddressMode::ClampToEdge;

    PassDesc compose;
    compose.name          = u8"compose";
    compose.kind          = DrawKind::Scene;
    compose.camera        = camera;
    compose.inputs        = { ImageInput::byTexture(texture, point_clamp), ImageInput::byTarget(source) };
    vn::test::registerPassForTest(engine, compose);

    engine->frame();

    const auto& inputs = backend->last_pass_inputs;
    ASSERT_EQ(inputs.size(), 2u) << "one entry per declaration, in declaration order";
    EXPECT_EQ(inputs[0].kind, ImageSource::Kind::ImportedTexture);
    EXPECT_EQ(inputs[0].texture, texture.get());
    EXPECT_EQ(inputs[0].revision, texture->revision());
    ASSERT_TRUE(inputs[0].sampler.has_value()) << "the declaration's state survives resolution";
    EXPECT_EQ(*inputs[0].sampler, point_clamp);
    EXPECT_EQ(inputs[1].kind, ImageSource::Kind::ProducedTarget);
    EXPECT_EQ(inputs[1].target, source.get());
    EXPECT_FALSE(inputs[1].sampler.has_value()) << "a produced input has no sampler declaration";
}

TEST(PassChainTest, AFullscreenPassKeepsImportedTextureInputsForItsProgram)
{
    // A FullscreenPass may declare an imported texture next to its produced source. The full-screen ABI binds the
    // imported image at the sampler binding the program declares beyond the source's attachments; the engine
    // must hand both to the backend, in declaration order, instead of rejecting the pass.
    auto engine  = vn::make_shared<RenderEngine>();
    auto camera  = vn::make_shared<Camera>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto source = vn::make_shared<RenderTarget>();
    source->setSize(64, 64);
    source->attachColor(RenderTarget::ColorFormat::RGBA8);

    PassDesc producer;
    producer.name    = u8"producer";
    producer.kind    = DrawKind::Scene;
    producer.camera  = camera;
    producer.content = vn::test::emptySceneForTest();
    producer.target  = vn::graphics::Target::explicitTarget(source);
    vn::test::registerPassForTest(engine, producer);

    const sptr<Texture2D> texture = vn::make_shared<Texture2D>(4, 4, PixelFormat::Rgba8Unorm);
    PassDesc                       screen;
    screen.name          = u8"screen";
    screen.kind          = DrawKind::Fullscreen;
    screen.camera        = camera;
    screen.program       = fullscreenCopyProgram(1); // binding 1 is the imported texture's slot
    screen.inputs        = { ImageInput::byTexture(texture), ImageInput::byTarget(source) };
    vn::test::registerPassForTest(engine, screen);

    const std::size_t before = engine->diagnosticCount(DiagnosticCategory::ContentSkipped);
    engine->frame();

    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::ContentSkipped), before) << "the engine no longer rejects a FullscreenPass imported input";
    const auto& inputs = backend->last_pass_inputs;
    ASSERT_EQ(inputs.size(), 2u) << "one entry per declaration, in declaration order";
    EXPECT_EQ(inputs[0].kind, ImageSource::Kind::ImportedTexture);
    EXPECT_EQ(inputs[0].texture, texture.get());
    EXPECT_EQ(inputs[1].kind, ImageSource::Kind::ProducedTarget);
    EXPECT_EQ(inputs[1].target, source.get());
}

TEST(PassChainTest, DeferredPresetFallsBackToBuiltinPrograms)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    // No programs supplied: the build supplies its built-in temporary
    // G-buffer geometry + deferred-lighting programs.
    BuiltinPipelineDesc opts;
    opts.camera           = cam;
    opts.content          = content;
    opts.path             = ShadingPath::Deferred;
    opts.offscreen_width  = 640;
    opts.offscreen_height = 360;

    auto pipeline = BuiltinPipeline::build(engine, opts);

    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 2u);
    EXPECT_TRUE(drawsToWindow(pipeline->presentingPass(), cam));
    // The lighting window pass received the built-in default fragment program.
    const sptr<RenderPass> light = pipeline->presentingPass();
    ASSERT_NE(light, nullptr);
    EXPECT_NE(light->program(), nullptr);
}

TEST(PassChainTest, DeferredPathRefusesWithoutContent)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto cam    = vn::make_shared<Camera>();

    // A Deferred main pass needs a content scene to fill its G-buffer.
    BuiltinPipelineDesc opts;
    opts.camera   = cam;
    opts.path     = ShadingPath::Deferred;
    auto pipeline = BuiltinPipeline::build(engine, opts);

    EXPECT_EQ(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 0u);
}

/*
 * @brief The depth-sharing edge is a VALUE, and the PASS declares it while the target stores the mechanism.
 *
 * The edge used to be a field written on the target by whoever built it, which made a scheduling relationship look
 * like a property of one resource. It is now a DepthView: it names the image (and keeps it alive), it can be cleared
 * by naming nothing, a pass states it, and the target a pass draws into receives it as the mechanism a backend builds
 * its framebuffer from. Moving a pass to another target carries the edge with it - the pass is what draws.
 */
TEST(DepthViewTest, APassStatesTheDepthEdgeAndItsTargetGetsTheMechanism)
{
    auto lender = vn::make_shared<RenderTarget>();
    lender->attachDepth(RenderTarget::DepthFormat::D24);
    lender->setSize(64, 64);
    auto borrower = vn::make_shared<RenderTarget>();
    borrower->attachColor(RenderTarget::ColorFormat::RGBA8);
    borrower->setSize(64, 64);

    const DepthView nothing;
    EXPECT_FALSE(nothing.isValid());
    EXPECT_EQ(nothing.target(), nullptr);

    // The target-level mechanism, now spelled as the value it stores.
    borrower->shareDepth(depthViewOf(lender));
    EXPECT_TRUE(borrower->sharedDepth().isValid());
    EXPECT_EQ(borrower->sharedDepth().target(), lender.get());
    EXPECT_EQ(borrower->depthSource(), lender.get());
    borrower->shareDepth(DepthView{});
    EXPECT_FALSE(borrower->sharedDepth().isValid()) << "an invalid view clears the sharing";
    EXPECT_FALSE(borrower->hasDepth()) << "and the target owns no depth again";

    // A pass states the edge; the engine applies the declaration to the target the pass draws into.
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto drawn_into = vn::make_shared<RenderTarget>();
    drawn_into->attachColor(RenderTarget::ColorFormat::RGBA8);
    drawn_into->setSize(64, 64);
    PassDesc desc;
    desc.kind       = DrawKind::Scene;
    desc.target     = vn::graphics::Target::explicitTarget(drawn_into);
    desc.depth_view = depthViewOf(lender);
    const auto pass = vn::test::applyPassForTest(engine, desc);
    ASSERT_NE(pass, nullptr);
    ASSERT_TRUE(pass->depthView().has_value());
    EXPECT_TRUE(pass->depthView()->isValid());
    EXPECT_EQ(pass->depthView()->target(), lender.get());
    EXPECT_EQ(drawn_into->depthSource(), lender.get()) << "the pass' declaration reached the target's mechanism";

    // Moving the pass to another target carries the edge with it; the target it left keeps what it was told (a
    // second pass may still draw into it against the same depth).
    auto moved = vn::make_shared<RenderTarget>();
    moved->attachColor(RenderTarget::ColorFormat::RGBA8);
    moved->setSize(64, 64);
    vn::test::updatePassForTest(engine, pass, [&moved](PassDesc& stated) { stated.target = vn::graphics::Target::explicitTarget(moved); });
    EXPECT_EQ(moved->depthSource(), lender.get()) << "the edge follows the pass";
    EXPECT_EQ(drawn_into->depthSource(), lender.get()) << "the target it left was not un-said by someone else";

    // Clearing the declaration is a statement of its own: the pass draws against its target's own depth again.
    // (An INVALID view is the stated form of "no borrowed depth"; a declaration that states nothing at all leaves
    // another pass' edge alone - see RenderPass::adoptDesc.)
    vn::test::updatePassForTest(engine, pass, [](PassDesc& stated) { stated.depth_view = DepthView{}; });
    ASSERT_TRUE(pass->depthView().has_value()) << "an explicit invalid view is still a stated view";
    EXPECT_FALSE(pass->depthView()->isValid());
    EXPECT_FALSE(moved->sharedDepth().isValid()) << "clearing the declaration clears the mechanism it set";
}

/*
 * @brief A LAYERED depth view is refused (and said once) instead of silently becoming the whole image.
 *
 * A target carries one depth image until layered targets land, so a view whose layer is not 0 names something this SDK
 * cannot point at. Refusing is the honest answer: applying it as "the whole image" would draw against the wrong depth
 * with no report at all.
 */
TEST(DepthViewTest, ALayeredDepthViewIsRefusedRatherThanPointingAtTheWholeImage)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto lender = vn::make_shared<RenderTarget>();
    lender->attachDepth(RenderTarget::DepthFormat::D24);
    lender->setSize(64, 64);
    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(64, 64);

    PassDesc desc;
    desc.kind       = DrawKind::Scene;
    desc.target     = vn::graphics::Target::explicitTarget(target);
    desc.depth_view = depthViewOf(lender, 2);

    const auto pass = vn::test::applyPassForTest(engine, desc);
    ASSERT_NE(pass, nullptr);
    EXPECT_FALSE(pass->depthView().has_value()) << "the declaration is refused, not stored";
    EXPECT_FALSE(target->sharedDepth().isValid()) << "and nothing was applied to the target";
    EXPECT_EQ(engine->diagnosticCount(), 1U) << "the refusal is said once";

    // The same condition, a second pass: no second sentence within the episode.
    vn::test::registerPassForTest(engine, desc);
    EXPECT_EQ(engine->diagnosticCount(), 1U);

    // A plan that states no layered view ends the episode; a later layered declaration reports again.
    ASSERT_TRUE(engine->applyPlan(Plan{}).applied());
    vn::test::registerPassForTest(engine, desc);
    EXPECT_EQ(engine->diagnosticCount(), 2U) << "a new layered declaration after a clean plan is a new episode";
}

/*
 * @brief One target draws against ONE depth image: a second, different declaration is refused once per pair.
 *
 * "The first declaration stands" is what keeps the picture coherent - whichever pass then draws into the target tests
 * against the depth the target was built with. A repeated identical declaration (the same target and the same image)
 * is not a second conflict, and the declaration that agrees with the target is accepted silently.
 */
TEST(DepthViewTest, TwoDifferentDepthViewsForOneTargetAreRefusedOnce)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto first = vn::make_shared<RenderTarget>();
    first->attachDepth(RenderTarget::DepthFormat::D24);
    first->setSize(64, 64);
    auto second = vn::make_shared<RenderTarget>();
    second->attachDepth(RenderTarget::DepthFormat::D24);
    second->setSize(64, 64);
    auto drawn_into = vn::make_shared<RenderTarget>();
    drawn_into->attachColor(RenderTarget::ColorFormat::RGBA8);
    drawn_into->setSize(64, 64);

    PassDesc agrees;
    agrees.kind         = DrawKind::Scene;
    agrees.target       = vn::graphics::Target::explicitTarget(drawn_into);
    agrees.depth_view   = depthViewOf(first);
    const auto accepted = vn::test::applyPassForTest(engine, agrees);
    ASSERT_NE(accepted, nullptr);
    ASSERT_TRUE(accepted->depthView().has_value());
    EXPECT_TRUE(accepted->depthView()->isValid());
    EXPECT_EQ(drawn_into->depthSource(), first.get());
    EXPECT_EQ(engine->diagnosticCount(), 0U) << "the first declaration is not a conflict";

    PassDesc disagrees   = agrees;
    disagrees.depth_view = depthViewOf(second);
    const auto refused   = vn::test::applyPassForTest(engine, disagrees);
    ASSERT_NE(refused, nullptr);
    EXPECT_FALSE(refused->depthView().has_value()) << "the conflicting declaration is refused";
    EXPECT_EQ(drawn_into->depthSource(), first.get()) << "the first one stands";
    EXPECT_EQ(engine->diagnosticCount(), 1U) << "the conflict is said once";

    // The same conflict again: the same sentence is not repeated.
    vn::test::registerPassForTest(engine, disagrees);
    EXPECT_EQ(engine->diagnosticCount(), 1U);

    // A pass that agrees with what the target already has is accepted silently.
    const auto agreeing = vn::test::applyPassForTest(engine, agrees);
    ASSERT_NE(agreeing, nullptr);
    ASSERT_TRUE(agreeing->depthView().has_value());
    EXPECT_TRUE(agreeing->depthView()->isValid());
    EXPECT_EQ(engine->diagnosticCount(), 1U);
}

/*
 * @brief An IN-PLACE update runs the same depth-edge rules as adding a node.
 *
 * The node survives a same-kind plan update, so the update path used to adopt `PassDesc` directly - bypassing the
 * layered and conflicting-view refusals that only `makePassNode` applied. A host could retarget one target's depth
 * or store a layered declaration by updating an existing row instead of adding one. Both paths now go through one
 * admission rule, and the refused declaration is dropped from the node as it is on addition.
 */
TEST(DepthViewTest, AnInPlaceUpdateRunsTheSameDepthEdgeRulesAsRegistration)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto first_lender = vn::make_shared<RenderTarget>();
    first_lender->attachDepth(RenderTarget::DepthFormat::D24);
    first_lender->setSize(64, 64);
    auto second_lender = vn::make_shared<RenderTarget>();
    second_lender->attachDepth(RenderTarget::DepthFormat::D24);
    second_lender->setSize(64, 64);
    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(64, 64);

    PassDesc desc;
    desc.name       = u8"main";
    desc.kind       = DrawKind::Scene;
    desc.target     = vn::graphics::Target::explicitTarget(target);
    desc.depth_view = depthViewOf(first_lender);
    const auto pass = vn::test::applyPassForTest(engine, desc);
    ASSERT_NE(pass, nullptr);
    ASSERT_TRUE(pass->depthView().has_value());
    EXPECT_EQ(target->depthSource(), first_lender.get());

    // A CONFLICTING UPDATE: the first edge stands and the refused view is not kept on the node.
    const auto conflict = vn::test::updatePassForTest(engine, pass, [&](PassDesc& stated) { stated.depth_view = depthViewOf(second_lender); });
    ASSERT_EQ(conflict, pass) << "a same-kind update keeps the node";
    EXPECT_FALSE(conflict->depthView().has_value()) << "the conflicting declaration is refused and dropped";
    EXPECT_EQ(target->depthSource(), first_lender.get()) << "the target kept its first edge";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 1u);

    // A LAYERED UPDATE: refused and dropped too, and the target is not touched.
    const auto layered = vn::test::updatePassForTest(engine, pass, [&](PassDesc& stated) { stated.depth_view = depthViewOf(first_lender, 2); });
    ASSERT_EQ(layered, pass);
    EXPECT_FALSE(layered->depthView().has_value());
    EXPECT_EQ(target->depthSource(), first_lender.get());
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 2u);

    // Re-stating the same refused pair is the same episode, not a second report.
    (void)vn::test::updatePassForTest(engine, pass, [&](PassDesc& stated) { stated.depth_view = depthViewOf(second_lender); });
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 2u);
}

/*
 * @brief A depth-view episode ends with its target: a replacement at the same address is a new pair.
 *
 * The conflict set used to keep raw target addresses across removals; a destroyed target's block handed to a new
 * target made the new target inherit the old target's "already reported" state. Pruning when the last row naming
 * the target leaves makes the episode describe that target, not that address.
 */
TEST(DepthViewTest, ADepthConflictEpisodeEndsWhenItsTargetLeavesTheTable)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto lender_a = vn::make_shared<RenderTarget>();
    lender_a->attachDepth(RenderTarget::DepthFormat::D24);
    lender_a->setSize(64, 64);
    auto lender_b = vn::make_shared<RenderTarget>();
    lender_b->attachDepth(RenderTarget::DepthFormat::D24);
    lender_b->setSize(64, 64);

    const auto make_drawn = [] {
        auto target = vn::make_shared<RenderTarget>();
        target->attachColor(RenderTarget::ColorFormat::RGBA8);
        target->setSize(64, 64);
        return target;
    };
    auto drawn = make_drawn();
    RenderTarget* const old_address = drawn.get();

    {
        PassDesc accepted;
        accepted.kind       = DrawKind::Scene;
        accepted.target     = vn::graphics::Target::explicitTarget(drawn);
        accepted.depth_view = depthViewOf(lender_a);
        ASSERT_NE(vn::test::applyPassForTest(engine, accepted), nullptr);
        ASSERT_EQ(drawn->depthSource(), lender_a.get());

        PassDesc refused = accepted;
        refused.depth_view = depthViewOf(lender_b);
        ASSERT_NE(vn::test::applyPassForTest(engine, refused), nullptr);
        EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 1u);
    }

    // THE TARGET LEAVES THE TABLE AND IS DESTROYED; the next live target takes its address back.
    ASSERT_TRUE(engine->applyPlan(Plan{}).applied());
    drawn.reset();
    std::vector<vn::sptr<RenderTarget>> held;
    vn::sptr<RenderTarget>              recycled;
    for (int attempt = 0; attempt < 128 && recycled == nullptr; ++attempt) {
        auto candidate = make_drawn();
        if (candidate.get() == old_address) {
            recycled = std::move(candidate);
        }
        else {
            held.push_back(std::move(candidate));
        }
    }
    if (recycled == nullptr) {
        GTEST_SKIP() << "this allocator did not hand the removed target's address back";
    }

    // A new target starts without a shared depth; the first declaration installs its edge, and the conflicting second
    // declaration is a new episode on the new target - not suppressed because the address is the same.
    PassDesc fresh_a;
    fresh_a.kind       = DrawKind::Scene;
    fresh_a.target     = vn::graphics::Target::explicitTarget(recycled);
    fresh_a.depth_view = depthViewOf(lender_a);
    ASSERT_NE(vn::test::applyPassForTest(engine, fresh_a), nullptr);
    ASSERT_EQ(recycled->depthSource(), lender_a.get());

    PassDesc fresh_b = fresh_a;
    fresh_b.depth_view = depthViewOf(lender_b);
    const auto second = vn::test::applyPassForTest(engine, fresh_b);
    ASSERT_NE(second, nullptr);
    EXPECT_FALSE(second->depthView().has_value());
    EXPECT_EQ(recycled->depthSource(), lender_a.get());
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 2u)
        << "the new target's conflict must be reported, not suppressed by a recycled address";
}

/*
 * @brief A TRANSIENT target receives its pass' depth edge at compile, and a second, different edge is refused once.
 *
 * The transient target exists only during the frame compile, so the declaration is applied to the resolved target
 * then instead of at pass registration (when there is no target to apply it to).
 */
TEST(DepthViewTest, ATransientTargetReceivesAndRefusesDepthEdgesAtCompile)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto first_lender  = vn::make_shared<RenderTarget>();
    first_lender->attachDepth(RenderTarget::DepthFormat::D24);
    first_lender->setSize(64, 64);
    auto second_lender = vn::make_shared<RenderTarget>();
    second_lender->attachDepth(RenderTarget::DepthFormat::D24);
    second_lender->setSize(64, 64);

    auto camera = vn::make_shared<Camera>();
    PassDesc first;
    first.name       = u8"first_transient";
    first.kind       = DrawKind::Scene;
    first.order      = 0;
    first.camera     = camera;
    first.content    = vn::test::emptySceneForTest();
    first.target     = Target::transient(u8"temp");
    first.depth_view = depthViewOf(first_lender);
    PassDesc second = first;
    second.name       = u8"second_transient";
    second.order      = 10;
    second.depth_view = depthViewOf(second_lender);

    Plan plan;
    plan.passes.push_back(first);
    plan.passes.push_back(second);
    ASSERT_TRUE(engine->applyPlan(plan).applied());
    ASSERT_TRUE(engine->frame().ran());

    RenderTarget* const transient = engine->transientTarget(u8"temp");
    ASSERT_NE(transient, nullptr);
    EXPECT_EQ(transient->sharedDepth().target(), first_lender.get()) << "the first declaration's edge is applied";
    EXPECT_FALSE(engine->pass(u8"second_transient")->depthView().has_value()) << "the conflicting declaration is refused";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 1u) << "and said once";

    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 1u) << "not repeated on the next frame";
}

/*
 * @brief A pass states ONE clear colour per attachment, and an unstated attachment keeps transparent black.
 *
 * The per-attachment spelling exists for MRT: a G-buffer's normal image wants (0,0,1,0), not the pass' colour and
 * not the transparent black that means "nothing drawn here". The single-colour spelling stays the common case, and
 * both travel as one policy so a backend reads one fact rather than a list plus a fallback.
 */
TEST(RenderPassTest, EachAttachmentClearColourTravelsWithThePassPolicy)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(32, 32);

    PassDesc desc;
    desc.kind        = DrawKind::Scene;
    desc.target      = vn::graphics::Target::explicitTarget(target);
    desc.attachments = AttachmentPolicy(vn::Color(255, 0, 0, 255).toLinear(), true);
    desc.attachments->extra_colors.push_back(vn::Color(0, 255, 0, 255).toLinear());

    const auto pass = vn::test::applyPassForTest(engine, desc);
    ASSERT_NE(pass, nullptr);
    EXPECT_EQ(pass->clearColor(0), vn::Color(255, 0, 0, 255).toLinear()) << "the single colour is attachment 0";
    EXPECT_EQ(pass->clearColor(1), vn::Color(0, 255, 0, 255).toLinear()) << "the stated extra reaches its attachment";
    EXPECT_EQ(pass->clearColor(2), vn::Color(0, 0, 0, 0).toLinear()) << "an attachment nobody stated keeps transparent black";
}

TEST(PassChainTest, DeferredPresetWithTransparentContentBuildsComposite)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto overlay = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc opts;
    opts.camera           = cam;
    opts.content          = content;
    opts.transparent      = overlay;
    opts.path             = ShadingPath::Deferred;
    opts.offscreen_width  = 640;
    opts.offscreen_height = 360;

    auto pipeline = BuiltinPipeline::build(engine, opts);

    ASSERT_NE(pipeline, nullptr);
    // G-buffer + lighting INTO the composite + forward transparent + present:
    // four registered passes (the opaque scene is rasterised once — the
    // composite reuses the G-buffer depth instead of re-rendering it).
    EXPECT_EQ(engine->passCount(), 4u);
    EXPECT_TRUE(drawsToWindow(pipeline->presentingPass(), cam));

    // Both off-screen stages exist: the G-buffer (sampled by the lighting) and
    // the composite (baked off-screen, then presented to the window).
    const sptr<RenderTarget> gbuffer   = pipeline->target(BuiltinPipeline::kGBufferTarget);
    const sptr<RenderTarget> composite = pipeline->target(BuiltinPipeline::kCompositeTarget);
    ASSERT_NE(gbuffer, nullptr);
    ASSERT_NE(composite, nullptr);
    EXPECT_NE(composite, gbuffer);
    // The composite borrows the G-buffer depth (single opaque rasterisation),
    // which forces the G-buffer depth to stay an attachment (not sampleable).
    EXPECT_TRUE(composite->hasDepth());
    EXPECT_EQ(composite->depthSource(), gbuffer);
    EXPECT_FALSE(gbuffer->isDepthPromoted());
    EXPECT_TRUE(composite->isDepthPromoted()); // (irrelevant: composite has no own depth)

    // The window pass is the PRESENT pass: it carries the view camera (so
    // RenderControl / SceneView add no default forward pass), targets the
    // window, does not clear, and consumes the published composite.
    const sptr<RenderPass> present = pipeline->presentingPass();
    ASSERT_NE(present, nullptr);
    EXPECT_EQ(present->camera(), cam.get());
    EXPECT_EQ(present->renderTarget(), nullptr);
    EXPECT_FALSE(present->isClearEnabled());
    const auto& inputs = present->inputs();
    ASSERT_EQ(inputs.size(), 1u);
    EXPECT_EQ(inputs.front().kind(), ImageInput::Kind::Target) << "the wire is the object the recipe holds";
    EXPECT_EQ(inputs.front().target(), pipeline->target(BuiltinPipeline::kCompositeTarget));

    // Sizing is creator-maintained for both off-screen targets together.
    pipeline->resize(1280, 720, 1.0);
    EXPECT_EQ(pipeline->target(BuiltinPipeline::kGBufferTarget)->width(), 1280);
    EXPECT_EQ(pipeline->target(BuiltinPipeline::kCompositeTarget)->width(), 1280);
    EXPECT_EQ(pipeline->target(BuiltinPipeline::kGBufferTarget)->height(), 720);
    EXPECT_EQ(pipeline->target(BuiltinPipeline::kCompositeTarget)->height(), 720);
}

/**
 * @brief A BACKGROUND is the chain's own pass: above the shading, below the transparent content, and drawn with the
 *        SDK's program-and-state pair.
 *
 * The three facts a host cannot check on screen once the picture is drawn: the scene the sky draws is NOT the picture's
 * content (the G-buffer override, the shadow fit and the content's bounding box would all see it otherwise), the pass
 * sits where the depth test can still see what the content wrote, and the content carries the state
 * `skyboxRenderState()` states - the half a program alone cannot promise.
 */
TEST(PassChainTest, ABackgroundIsAChainOwnedPassAboveTheShading)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto overlay = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));

    BuiltinPipelineDesc opts;
    opts.camera      = cam;
    opts.content     = content;
    opts.transparent = overlay;
    opts.path        = ShadingPath::Forward;
    // DECLARED, with no environment yet: the pass and its scene exist and draw nothing until setBackgroundMap (which is
    // the shape an asset that streams in needs - see BackgroundOptions).
    opts.background  = BackgroundOptions{};

    auto pipeline = BuiltinPipeline::build(engine, opts);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 3u) << "main + background + forward transparent: one pass per drawing step";

    const sptr<RenderPass> sky = pipeline->passByRole(BuiltinPipeline::kBackgroundRole);
    ASSERT_NE(sky, nullptr) << "a declared background is a pass of the chain";

    // A BACKGROUND IS NOT CONTENT: its own scene, so no pass that walks the picture's content (and no query on its
    // bounds) can reach it (graphics-rendering.md 2.15).
    const PassDesc declaration = sky->declaration();
    ASSERT_NE(declaration.content, nullptr);
    EXPECT_NE(declaration.content.get(), content.get());
    EXPECT_NE(declaration.content.get(), overlay.get());

    // WHERE IT SITS: above the shading (the depth it tests is the one the content pass wrote) and below the transparent
    // content (which blends ONTO the sky instead of over an empty pixel).
    ASSERT_TRUE(declaration.order.has_value());
    EXPECT_EQ(*declaration.order, passStageOrder(PassStage::Transparent) - 1);
    EXPECT_GT(*declaration.order, passStageOrder(PassStage::Shading));

    // WHAT IT DOES WITH THE TARGET: keeps it (a background fills an empty pixel; it never clears the picture) and
    // tests without writing.
    ASSERT_TRUE(declaration.attachments.has_value());
    EXPECT_FALSE(declaration.attachments->clear_color);
    EXPECT_FALSE(declaration.attachments->clear_depth);
    EXPECT_EQ(declaration.state.depth, DepthPolicy::TestOnly);

    // NO ENVIRONMENT YET: the row is there (a map needs no re-registration) and draws nothing.
    EXPECT_FALSE(sky->isEnabled());

    // THE STATE IS THE PROGRAM'S OTHER HALF, folded onto the content's root - the reason a host does not have to
    // remember four invariants (see skyboxRenderState).
    auto* root = dynamic_cast<StateNode*>(declaration.content->root().get());
    ASSERT_NE(root, nullptr) << "the background's scene root states what a background is drawn with";
    const RenderState state = skyboxRenderState();
    ASSERT_TRUE(state.depth.has_value());
    ASSERT_TRUE(state.cullMode.has_value());
    EXPECT_EQ(root->depth(), state.depth);
    EXPECT_EQ(root->cullMode(), state.cullMode);
    EXPECT_EQ(root->cullMode(), CullMode::Front) << "the shell behind the eye is culled: the depth test cannot reject it";

    // THE FRAME SAYS SO: three rows, in the order the depth test needs, and no complaint about a scene that was never
    // published - the chain publishes the one it owns (see PassChain::publishContent).
    pipeline->publishContent();
    (void)content->publish();
    const std::size_t problems_before = engine->diagnosticCount();
    engine->frame();

    EXPECT_EQ(engine->diagnosticCount(), problems_before);
    const FrameTable& table = engine->frameTable();
    ASSERT_EQ(table.passes.size(), 3u);
    EXPECT_EQ(table.passes[0].name, String(u8"main"));
    EXPECT_EQ(table.passes[1].name, String(u8"skybox"));
    EXPECT_EQ(table.passes[2].name, String(u8"forward_transparent"));
    EXPECT_EQ(table.passes[1].content, declaration.content.get()) << "the row draws the background's own scene";
    EXPECT_LT(table.passes[1].order, table.passes[2].order) << "the background is what the transparent content blends over";
}

/**
 * @brief A declared background is a STRUCTURAL choice on the Deferred path, and its map is a live switch.
 *
 * The background tests depth, and the depth it has to test against is the G-buffer's - the same reason a transparent
 * scene forces the off-screen composite. The second half is the asset that arrives late: the map and the pass' enabled
 * flag are one answer, so installing an environment is one statement and no pass is re-registered.
 */
TEST(PassChainTest, ABackgroundMakesTheDeferredChainCompositeAndInstallsItsMap)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc opts;
    opts.camera           = cam;
    opts.content          = content;
    opts.path             = ShadingPath::Deferred;
    opts.offscreen_width  = 64;
    opts.offscreen_height = 64;
    opts.background       = BackgroundOptions{};

    auto pipeline = BuiltinPipeline::build(engine, opts);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(engine->passCount(), 4u) << "G-buffer + lighting (into the composite) + background + present";

    ASSERT_NE(pipeline->target(BuiltinPipeline::kCompositeTarget), nullptr) << "a background that tests depth needs the composite";
    ASSERT_NE(pipeline->target(BuiltinPipeline::kGBufferTarget), nullptr);

    const sptr<RenderPass> sky = pipeline->passByRole(BuiltinPipeline::kBackgroundRole);
    ASSERT_NE(sky, nullptr);
    const PassDesc declaration = sky->declaration();
    // The composite owns no depth of its own, so the edge says whose depth the sky tests: the G-buffer's, exactly as the
    // lighting and the transparent passes state it.
    ASSERT_TRUE(declaration.depth_view.has_value());
    EXPECT_EQ(declaration.depth_view->target(), pipeline->target(BuiltinPipeline::kGBufferTarget));
    EXPECT_EQ(declaration.target.target(), pipeline->target(BuiltinPipeline::kCompositeTarget));

    // THE ENVIRONMENT ARRIVES LATER: one statement installs it, and it turns the pass on with it.
    auto cube = vn::make_shared<CubeMap>(4, PixelFormat::Rgba8Unorm);
    EXPECT_TRUE(BuiltinPipeline::setBackgroundMap(*pipeline, cube));
    EXPECT_TRUE(sky->isEnabled());
    // ... and removing it turns the pass off, so what is sampled and what is drawn cannot disagree.
    EXPECT_TRUE(BuiltinPipeline::setBackgroundMap(*pipeline, nullptr));
    EXPECT_FALSE(sky->isEnabled());

    // A CHAIN THAT DECLARED NONE HAS NOTHING TO INSTALL INTO: the refusal is the answer a host can act on, not a
    // silently ignored call.
    BuiltinPipelineDesc bare;
    bare.camera  = cam;
    bare.content = content;
    bare.path    = ShadingPath::Deferred;
    auto without = BuiltinPipeline::build(engine, bare);
    ASSERT_NE(without, nullptr);
    EXPECT_EQ(without->passByRole(BuiltinPipeline::kBackgroundRole), nullptr);
    EXPECT_FALSE(BuiltinPipeline::setBackgroundMap(*without, cube));
}

TEST(PassChainTest, ARefusedBackgroundSwitchLeavesTheMaterialUntouched)
{
    // The map and the pass' enabled flag are ONE statement: a refused commit must not leave the material carrying a
    // map that no pass draws.
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();
    BuiltinPipelineDesc opts;
    opts.camera           = cam;
    opts.content          = content;
    opts.path             = ShadingPath::Deferred;
    opts.offscreen_width  = 64;
    opts.offscreen_height = 64;
    opts.background       = BackgroundOptions{};
    auto pipeline         = BuiltinPipeline::build(engine, opts);
    ASSERT_NE(pipeline, nullptr);

    const sptr<RenderPass> sky = pipeline->passByRole(BuiltinPipeline::kBackgroundRole);
    ASSERT_NE(sky, nullptr);
    const Scene* const backdrop = sky->content();
    ASSERT_NE(backdrop, nullptr);
    auto* root = dynamic_cast<StateNode*>(backdrop->root().get());
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(root->children().size(), 1u);
    auto* geometry = dynamic_cast<Geometry*>(root->children().front().get());
    ASSERT_NE(geometry, nullptr);
    const sptr<Material> material = geometry->material().asset();
    ASSERT_NE(material, nullptr);
    ASSERT_EQ(material->resolved().textures[static_cast<std::size_t>(TextureSlot::BaseColor)].texture, nullptr);

    // Make the chain's whole row set invalid: the background switch is refused.
    PassDesc broken;
    broken.name   = u8"broken_row";
    broken.stage  = PassStage::Shading;
    broken.kind   = DrawKind::Scene;
    broken.target = Target::transient(String());
    ASSERT_TRUE(pipeline->addPass(broken));

    auto cube = vn::make_shared<CubeMap>(4, PixelFormat::Rgba8Unorm);
    EXPECT_FALSE(BuiltinPipeline::setBackgroundMap(*pipeline, cube));
    EXPECT_FALSE(sky->isEnabled());
    EXPECT_EQ(material->resolved().textures[static_cast<std::size_t>(TextureSlot::BaseColor)].texture, nullptr)
        << "a refused switch must not install the environment";
}

TEST(PassChainTest, AHostPassUnderTheBackgroundRoleIsLeftUntouchedBySetBackgroundMap)
{
    // A CHAIN THAT IS NOT THE RECIPE'S BACKGROUND: a host may state its own pass under the role name (the role is
    // public vocabulary). The background switch has no background to install, so it must answer false without
    // clearing that pass' enabled flag or touching its content.
    auto engine = vn::make_shared<RenderEngine>();
    auto camera = vn::make_shared<Camera>();
    auto content = vn::test::emptySceneForTest();

    PassDesc own;
    own.name    = u8"host_sky";
    own.camera  = camera;
    own.content = content;
    PassChain chain(engine->passes(engine), engine->diagnostics(engine));
    ASSERT_TRUE(chain.addPass(own, String(BuiltinPipeline::kBackgroundRole)));
    ASSERT_TRUE(chain.apply().applied());

    const sptr<RenderPass> pass = chain.passByRole(String(BuiltinPipeline::kBackgroundRole));
    ASSERT_NE(pass, nullptr);
    ASSERT_TRUE(pass->isEnabled());
    const auto map = vn::make_shared<CubeMap>(4, PixelFormat::Rgba8Unorm);
    EXPECT_FALSE(BuiltinPipeline::setBackgroundMap(chain, map));
    EXPECT_TRUE(pass->isEnabled()) << "a foreign pass under the role is not switched off by a refused background call";
    EXPECT_EQ(pass->content(), content.get());
}

/**
 * @brief What a recipe writes down is what the plan says: the tags, and the stages that place the passes.
 *
 * The builder's ordinary passes are DECLARATIONS now (see PassDesc), so this pins the part a reader of a plan
 * depends on: every row is labelled by the pass' name, and the order of the rows is the order the
 * declared STAGES imply rather than a number the builder picked out of the air.
 */
TEST(PassChainTest, TheRecipeIsAWrittenDeclarationAndThePlanSaysSo)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto overlay = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc opts;
    opts.camera           = cam;
    opts.content          = content;
    opts.transparent      = overlay;
    opts.path             = ShadingPath::Deferred;
    opts.offscreen_width  = 640;
    opts.offscreen_height = 360;

    auto pipeline = BuiltinPipeline::build(engine, opts);
    ASSERT_NE(pipeline, nullptr);

    const FrameTable plan = engine->frameTable();
    ASSERT_EQ(plan.passes.size(), 4u);
    // The stage is what ordered them: the numbers below are the stage orders, not choices of the recipe's.
    EXPECT_EQ(plan.passes[0].order, passStageOrder(PassStage::Geometry));
    EXPECT_EQ(plan.passes[1].order, passStageOrder(PassStage::Shading));
    EXPECT_EQ(plan.passes[2].order, passStageOrder(PassStage::Transparent));
    EXPECT_EQ(plan.passes[3].order, passStageOrder(PassStage::Present));
    // Every row is still a pass with a name, a camera and a place to draw: a declaration did not cost the plan
    // anything (see the deferred preset test above for what the passes themselves are).
    for (const PassRow& row : plan.passes) {
        EXPECT_FALSE(row.name.empty());
        EXPECT_EQ(row.camera, cam.get());
    }
}

/**
 * @brief The HUD overlays are DECLARATIONS too: what SHOWS them is a pass, what they ARE is content.
 *
 * The axis gizmo and the frame-rate readout used to be RenderPass subclasses whose execute() drew their own scene
 * and ignored the one the engine handed them. They are the two implementations of FrameUpdate, so this pins the
 * whole shape: the pass carries the overlay's own camera and content, the HUD stage's order and no clear; the
 * per-frame work is the object's own update(), and the CHAIN runs it before the frame.
 */
TEST(PassChainTest, TheHudOverlaysAreDeclarationsToo)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc opts;
    opts.camera              = cam;
    opts.content             = content;
    opts.path                = ShadingPath::Forward;
    opts.gizmo.source_camera = cam;
    opts.gizmo.box_size      = 96;
    opts.fps.enabled         = true;

    auto pipeline = BuiltinPipeline::build(engine, opts);
    ASSERT_NE(pipeline, nullptr);

    // Two handles per overlay, and they answer different questions (see PassChain::overlayContent / pass).
    AxisGizmo* const  gizmo        = vn::obj_cast<AxisGizmo>(pipeline->overlayContent(BuiltinPipeline::kGizmoRole));
    FpsOverlay* const readout      = vn::obj_cast<FpsOverlay>(pipeline->overlayContent(BuiltinPipeline::kStatsRole));
    const sptr<RenderPass> gizmo_pass = pipeline->passByRole(BuiltinPipeline::kGizmoRole);
    const sptr<RenderPass> readout_pass = pipeline->passByRole(BuiltinPipeline::kStatsRole);
    ASSERT_NE(gizmo, nullptr);
    ASSERT_NE(readout, nullptr);
    ASSERT_NE(gizmo_pass, nullptr);
    ASSERT_NE(readout_pass, nullptr);

    const FrameTable plan        = engine->frameTable();
    const PassRow* gizmo_row   = nullptr;
    const PassRow* readout_row = nullptr;
    for (const PassRow& row : plan.passes) {
        if (row.name == vn::String(u8"axis_gizmo")) {
            gizmo_row = &row;
        }
        if (row.name == vn::String(u8"fps_overlay")) {
            readout_row = &row;
        }
    }
    ASSERT_NE(gizmo_row, nullptr);
    ASSERT_NE(readout_row, nullptr);

    // The declaration says what the pass IS: the overlay's own camera and scene (it used to draw them behind the
    // engine's back), the HUD stage's order, and no clear.
    EXPECT_EQ(gizmo_row->order, passStageOrder(PassStage::Overlay) + opts.gizmo.order);
    EXPECT_EQ(readout_row->order, passStageOrder(PassStage::Overlay) + opts.fps.order);
    EXPECT_FALSE(gizmo_row->clears_color) << "a HUD draws over the picture it is on, it never washes it out";
    EXPECT_TRUE(gizmo_row->clears_depth) << "the marker owns the depth inside its box, so its arrows occlude each other";
    EXPECT_EQ(gizmo_row->camera, gizmo->camera().get());
    EXPECT_EQ(gizmo_row->content, gizmo->content().get());
    EXPECT_EQ(readout_row->camera, readout->camera().get());
    EXPECT_EQ(readout_row->content, readout->content().get());
    EXPECT_EQ(gizmo_pass->depthPolicy(), DepthPolicy::TestAndWrite) << "depth test + write: the arrows are solids that occlude each other";

    // And the per-frame work is LIVE: the mirror happens because the CHAIN updates its overlays before the frame
    // (FrameUpdate / PassChain::update), which is what SurfaceWindow::renderFrame does once per frame.
    cam->lookAt(vn::math::Vec3d(2.0, 3.0, 6.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    pipeline->update(engine->frameContext());
    engine->frame();

    const Vec3d source_forward = (cam->target() - cam->eye()).normalized();
    const Vec3d shown_forward  = (gizmo->camera()->target() - gizmo->camera()->eye()).normalized();
    EXPECT_NEAR(shown_forward.x, source_forward.x, 1.0e-6);
    EXPECT_NEAR(shown_forward.y, source_forward.y, 1.0e-6);
    EXPECT_NEAR(shown_forward.z, source_forward.z, 1.0e-6);
}

/**
 * @brief An overlay's per-frame work runs when the CHAIN updates, and never inside a frame.
 *
 * The update used to be a `std::function` inside the pass' declaration and the frame ran it (PassDesc::before_draw);
 * now the object owns it (FrameUpdate) and the chain calls it once per update() - so a host that skips the call gets
 * a frame drawing the state it already had, which is the approved behaviour change.
 */
TEST(PassChainTest, AnOverlaysUpdateRunsWhenTheChainUpdatesAndNeverInsideAFrame)
{
    class CountingOverlay : public vn::Object, public FrameUpdate {
      public:
        void onFrame(const FrameContext&) override
        {
            ++updates;
        }

        int updates = 0;
    };

    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto chain   = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
    auto overlay = vn::make_shared<CountingOverlay>();
    PassDesc hud;
    hud.name          = u8"counted_overlay";
    hud.stage         = PassStage::Overlay;
    hud.kind          = DrawKind::Scene;
    hud.attachments   = AttachmentPolicy::drawOver();
    ASSERT_TRUE(chain->addOverlay(String(u8"counted"), overlay.get(), hud));
    ASSERT_TRUE(chain->apply().applied());
    ASSERT_NE(chain->passByRole(String(u8"counted")), nullptr);

    chain->update(engine->frameContext());
    EXPECT_EQ(overlay->updates, 1) << "the chain runs its overlays' own per-frame work";

    engine->frame();
    EXPECT_EQ(overlay->updates, 1) << "a frame does not run an object's per-frame work ";

    chain->update(engine->frameContext());
    EXPECT_EQ(overlay->updates, 2) << "one call, one update - the host decides when";
}

/**
 * @brief An overlay's per-frame worker can be an object that is NOT its content (T42).
 *
 * addOverlay takes the worker from the content by cast, so a CONTROLLER that refills content it does not own had to
 * subclass the scene and inherit the hook. setOverlayUpdater states the worker instead: the last statement wins, the
 * content is no longer asked, and nullptr makes the overlay static again. The worker needs no Object base at all -
 * FrameUpdate is the whole contract - which is what lets a plain controller do the work.
 */
TEST(PassChainTest, AnOverlaysWorkerCanBeStatedAsAnotherObject)
{
    class CountingWorker : public FrameUpdate {
      public:
        void onFrame(const FrameContext&) override
        {
            ++updates;
        }

        int updates = 0;
    };

    // A content that DOES update itself: proves the statement overrides the discovery rather than adding to it.
    class CountingContent : public vn::Object, public FrameUpdate {
      public:
        void onFrame(const FrameContext&) override
        {
            ++updates;
        }

        int updates = 0;
    };

    auto engine  = vn::make_shared<RenderEngine>();
    auto chain   = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
    auto content = vn::make_shared<CountingContent>();
    CountingWorker worker;

    PassDesc hud;
    hud.name          = u8"controller_overlay";
    hud.stage         = PassStage::Overlay;
    hud.kind          = DrawKind::Scene;
    hud.attachments   = AttachmentPolicy::drawOver();
    ASSERT_TRUE(chain->addOverlay(String(u8"controlled"), content.get(), hud));
    ASSERT_TRUE(chain->apply().applied());

    chain->update(engine->frameContext());
    EXPECT_EQ(content->updates, 1) << "the content is the worker addOverlay discovered";
    EXPECT_EQ(worker.updates, 0);

    EXPECT_FALSE(chain->setOverlayUpdater(String(u8"absent"), &worker)) << "a role this chain has no overlay for is refused";

    EXPECT_TRUE(chain->setOverlayUpdater(String(u8"controlled"), &worker));
    chain->update(engine->frameContext());
    EXPECT_EQ(worker.updates, 1) << "the stated worker runs";
    EXPECT_EQ(content->updates, 1) << "and the content is no longer asked (the last statement wins)";

    EXPECT_TRUE(chain->setOverlayUpdater(String(u8"controlled"), nullptr));
    chain->update(engine->frameContext());
    EXPECT_EQ(worker.updates, 1) << "null makes the overlay static";
    EXPECT_EQ(content->updates, 1) << "the content's own hook does not come back either";
}

/**
 * @brief One update call hands EVERY overlay the same FrameContext.
 *
 * The value exists so two objects doing their own per-frame work inside one frame cannot disagree about which frame
 * they are in or how big the surface is - the axis gizmo and the FPS readout used to derive both from whatever they
 * could reach, and the readout ran its own clock.
 */
TEST(PassChainTest, OneUpdateHandsEveryOverlayTheSameFrameContext)
{
    class RecordingOverlay : public vn::Object, public FrameUpdate {
      public:
        void onFrame(const FrameContext& context) override
        {
            seen = context;
            ++count;
        }

        FrameContext seen;
        int          count = 0;
    };

    auto engine = vn::make_shared<RenderEngine>();
    auto chain  = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
    auto first  = vn::make_shared<RecordingOverlay>();
    auto second = vn::make_shared<RecordingOverlay>();

    PassDesc hud;
    hud.name          = u8"first_overlay";
    hud.stage         = PassStage::Overlay;
    hud.kind          = DrawKind::Scene;
    hud.attachments   = AttachmentPolicy::drawOver();
    ASSERT_TRUE(chain->addOverlay(String(u8"first"), first.get(), hud));
    hud.name = u8"second_overlay";
    ASSERT_TRUE(chain->addOverlay(String(u8"second"), second.get(), hud));
    ASSERT_TRUE(chain->apply().applied());

    FrameContext stated;
    stated.frame_number    = 42;
    stated.elapsed_seconds = 0.25;
    stated.area_width      = 1280;
    stated.area_height     = 720;
    stated.pixel_ratio     = 1.5;
    chain->update(stated);

    EXPECT_EQ(first->count, 1);
    EXPECT_EQ(second->count, 1);
    EXPECT_EQ(first->seen.frame_number, 42u);
    EXPECT_EQ(second->seen.frame_number, 42u) << "the second overlay sees the frame the first one saw";
    EXPECT_DOUBLE_EQ(second->seen.elapsed_seconds, 0.25) << "one interval for the whole update";
    EXPECT_EQ(second->seen.renderWidth(), 1920) << "one context, so one device-pixel answer";
}

TEST(PassChainTest, ForwardPresetWithTransparentContentStacksDepthOnPass)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto overlay = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc options;
    options.camera      = cam;
    options.content     = content;
    options.transparent = overlay;
    auto pipeline       = BuiltinPipeline::build(engine, options);

    ASSERT_NE(pipeline, nullptr);
    // Main order-0 window content pass + order-1 transparent content pass.
    EXPECT_EQ(engine->passCount(), 2u);
    ASSERT_NE(pipeline->presentingPass(), nullptr);
    EXPECT_TRUE(drawsToWindow(pipeline->presentingPass(), cam));
    EXPECT_EQ(engine->contentOf(pipeline->presentingPass()), content.get());
    // Forward composites nothing off-screen: no composite target.
    EXPECT_EQ(pipeline->target(BuiltinPipeline::kCompositeTarget), nullptr);
}

TEST(RenderPassTest, DepthStyleIsExplicitAndIndependentOfClear)
{
    // Depth style and the clear flag are two fields of ONE declaration, and the declaration is the only authoring
    // shape (see E-04): each statement below is a declaration diff adopted by the node.
    PassDesc desc;
    RenderPass pass;
    vn::graphics::detail::PassNode::adopt(pass, desc);
    // The depth policy is explicit and defaults on; it is NOT inferred from the
    // clear flag (a depth-on pass may skip clearing).
    EXPECT_EQ(pass.depthPolicy(), DepthPolicy::TestAndWrite);
    EXPECT_TRUE(pass.isClearEnabled());
    desc.state.depth = DepthPolicy::Disabled;
    vn::graphics::detail::PassNode::adopt(pass, desc);
    EXPECT_EQ(pass.depthPolicy(), DepthPolicy::Disabled);
    // The two axes are orthogonal: disabling the clear does not flip depth.
    desc.attachments = AttachmentPolicy::drawOver();
    vn::graphics::detail::PassNode::adopt(pass, desc);
    EXPECT_FALSE(pass.isClearEnabled());
    EXPECT_EQ(pass.depthPolicy(), DepthPolicy::Disabled);
    desc.state.depth = DepthPolicy::TestAndWrite;
    vn::graphics::detail::PassNode::adopt(pass, desc);
    EXPECT_EQ(pass.depthPolicy(), DepthPolicy::TestAndWrite);
    EXPECT_FALSE(pass.isClearEnabled());
    // All THREE values are reachable, and the middle one stays itself: a test-only pass must not be
    // flattened into "on" by reading a boolean and writing it back (the convenience pair that did
    // exactly that is gone — `state.depth` is the only spelling of this fact).
    desc.state.depth = DepthPolicy::TestOnly;
    vn::graphics::detail::PassNode::adopt(pass, desc);
    EXPECT_EQ(pass.depthPolicy(), DepthPolicy::TestOnly);
}

TEST(PassChainTest, DefaultGbufferTargetIsCanonicalLayout)
{
    auto gbuffer = defaultGbufferTarget(320, 180);
    ASSERT_NE(gbuffer, nullptr);
    EXPECT_EQ(gbuffer->width(), 320);
    EXPECT_EQ(gbuffer->height(), 180);
    EXPECT_EQ(gbuffer->colorCount(), 4); // base colour / normal+factors / emission+occlusion / position
    EXPECT_TRUE(gbuffer->hasDepth());
    // THE FORMATS ARE PART OF THE LAYOUT, and the albedo's is a measured choice (D5, 2026-09-25): the 8-bit
    // store's step reaches the eye multiplied by the light, so it is invisible under the demo's dim lighting
    // and clearly visible under a bright one (2 LSB of error / 16 levels against 1 LSB / 62 levels for the
    // half-float store - see ContentPassTest's `MeasureWhatAHalfFloatAlbedoWouldBuyEndToEnd`). Every attachment
    // that CAN carry a value above 1 or below 0 is half float for the same kind of reason: emission is HDR, and
    // the view position's z is negative (an 8-bit store clips it to zero, which the lighting reads as its
    // "nothing was drawn" background).
    EXPECT_EQ(gbuffer->colorFormat(0), RenderTarget::ColorFormat::RGBA16F); // base colour
    EXPECT_EQ(gbuffer->colorFormat(1), RenderTarget::ColorFormat::RGBA16F); // normal + roughness + metallic
    EXPECT_EQ(gbuffer->colorFormat(2), RenderTarget::ColorFormat::RGBA16F); // emission + occlusion (HDR)
    EXPECT_EQ(gbuffer->colorFormat(3), RenderTarget::ColorFormat::RGBA16F); // view position

    // Non-positive sizes fall back to the default resolution.
    auto fallback = defaultGbufferTarget(0, 0);
    ASSERT_NE(fallback, nullptr);
    EXPECT_EQ(fallback->width(), 640);
    EXPECT_EQ(fallback->height(), 360);
}

TEST(PassChainTest, GizmoOverlayConfiguredOnPreset)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc opts;
    opts.camera              = cam;
    opts.content             = content;
    opts.gizmo.source_camera = cam;
    opts.gizmo.pixel_ratio   = 2.0;
    opts.gizmo.box_size      = 128;

    auto pipeline = BuiltinPipeline::build(engine, opts);

    ASSERT_NE(pipeline, nullptr);
    ASSERT_NE(vn::obj_cast<AxisGizmo>(pipeline->overlayContent(BuiltinPipeline::kGizmoRole)), nullptr);
    // Window pass + the gizmo HUD pass.
    EXPECT_EQ(engine->passCount(), 2u);
    EXPECT_TRUE(drawsToWindow(pipeline->presentingPass(), cam));

    // resize() re-anchors the gizmo even without an off-screen target; a
    // frame draws both the window and the gizmo without crashing.
    pipeline->resize(1600, 900, 2.0);
    engine->frame();
}

TEST(PassChainTest, ResizeMapsOneSurfaceSizeIntoTheSpaceEachConsumerNeeds)
{
    auto engine     = vn::make_shared<RenderEngine>();
    auto content    = vn::make_shared<Scene>();
    auto cam        = vn::make_shared<Camera>();
    auto gbuf_prog  = vn::make_shared<ShaderProgram>();
    auto light_prog = vn::make_shared<ShaderProgram>();

    BuiltinPipelineDesc opts;
    opts.camera              = cam;
    opts.content             = content;
    opts.path                = ShadingPath::Deferred;
    opts.offscreen_width     = 640;
    opts.offscreen_height    = 360;
    opts.gbuffer_program     = gbuf_prog;
    opts.lighting_program    = light_prog;
    opts.gizmo.source_camera = cam;
    opts.gizmo.pixel_ratio   = 2.0;
    opts.gizmo.box_size      = 128;

    auto pipeline = BuiltinPipeline::build(engine, opts);
    ASSERT_NE(pipeline, nullptr);
    const sptr<RenderTarget> gbuffer = pipeline->target(BuiltinPipeline::kGBufferTarget);
    ASSERT_NE(gbuffer, nullptr);
    AxisGizmo* gizmo = vn::obj_cast<AxisGizmo>(pipeline->overlayContent(BuiltinPipeline::kGizmoRole));
    ASSERT_NE(gizmo, nullptr);
    // The overlay's BOX is stated on the pass that draws it (a declaration, see PassDesc): the content object
    // computes it from the surface size, the pass states it, and this is where a reader sees what the frame does.
    const sptr<RenderPass> gizmo_pass = pipeline->passByRole(BuiltinPipeline::kGizmoRole);
    ASSERT_NE(gizmo_pass, nullptr);

    // ONE call states the surface size the host HAS (logical - the number Qt reports and the number a
    // SceneView layout step hands over) plus the ratio, and the handle gives each consumer the space it
    // reads: the G-buffer is DEVICE sized (the light pass samples it 1:1 with the swapchain), while the
    // gizmo is laid out on the LOGICAL surface and applies the ratio itself.
    //
    // Both halves were wrong in opposite directions before: the signature offered no ratio, so a caller had
    // to pre-scale for the target and then re-call the HUD passes with the logical size to undo the damage
    // (which is what the app shell did). The old fixtures all ran at ratio 1.0, where the two spaces
    // coincide - so neither half was visible.
    pipeline->resize(800, 600, 2.0);

    EXPECT_EQ(gbuffer->width(), 1600);
    EXPECT_EQ(gbuffer->height(), 1200);

    ASSERT_TRUE(gizmo_pass->viewport().has_value());
    const Viewport gizmo_rect = *gizmo_pass->viewport();
    EXPECT_EQ(gizmo_rect.width, 256) << "the box side is a logical length converted once through the ratio";
    EXPECT_EQ(gizmo_rect.x, 24) << "the shared HUD margin is a logical length too";
    EXPECT_EQ(gizmo_rect.y, 600 * 2 - 24 - 256) << "anchored on the LOGICAL surface (600), ratio applied once";
}

/**
 * @brief A surface change is ONE plan: a refused resize states nothing, and no later apply() publishes it.
 *
 * `resize` lays every overlay out and hands the rectangles over as this chain's shape. It used to write the rows
 * first and apply afterwards, ignoring the answer - so a refusal left the chain stating rectangles the engine never
 * took, and the next unrelated `apply()` (a switch, a mode, a rebuild) published them: an overlay pinned for a
 * surface size no picture was ever drawn at. The surface change is now the same all-or-nothing statement every other
 * live edit is (`restate`), so `false` from the commit means the shape the caller stated is still the shape the
 * engine holds.
 */
TEST(PassChainTest, ARefusedSurfaceChangeStatesNothing)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto chain  = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    // Half the surface's width: a layout whose answer is visibly different for the two sizes below.
    const auto half_width = [](int width, int /*height*/, double /*ratio*/) { return Viewport{ 0, 0, width / 2, 100 }; };

    PassDesc hud;
    hud.name          = u8"laid_out_overlay";
    hud.stage         = PassStage::Overlay;
    hud.kind          = DrawKind::Scene;
    hud.attachments   = AttachmentPolicy::drawOver();
    hud.viewport      = Viewport{ 0, 0, 100, 100 };
    ASSERT_TRUE(chain->addOverlay(u8"overlay", nullptr, hud, half_width));

    // A ROW THE PLAN CANNOT STATE: a name input no pass publishes and no host binding serves, which the plan's own
    // validation refuses (plan-time, not a frame report), so every commit of this chain fails until it is fixed.
    PassDesc broken;
    broken.name = u8"broken_reader";
    broken.stage     = PassStage::Overlay;
    broken.kind      = DrawKind::Fullscreen;
    broken.inputs.push_back(ImageInput::byName(u8"nobody_publishes_this"));
    ASSERT_TRUE(chain->addPass(broken));
    EXPECT_FALSE(chain->apply().applied()) << "the shape is invalid while the reader names a name nobody serves";
    EXPECT_EQ(chain->passByRole(u8"overlay"), nullptr) << "nothing was registered, so nothing can be read back yet";

    // The surface change is refused too - and it must state nothing.
    chain->resize(800, 600, 1.0);

    // Fix the plan. This commit publishes the whole shape; the overlay must carry the rectangle it DECLARED, not the
    // one the refused resize computed - otherwise the refusal was only a report and the layout landed later.
    PassDesc fixed = broken;
    fixed.inputs.clear();
    ASSERT_TRUE(chain->restate(fixed).applied());
    const sptr<RenderPass> overlay_pass = chain->passByRole(u8"overlay");
    ASSERT_NE(overlay_pass, nullptr);
    ASSERT_TRUE(overlay_pass->viewport().has_value());
    EXPECT_EQ(overlay_pass->viewport()->width, 100) << "the refused surface change is not published by a later apply()";

    // ...and a resize the engine DOES take states the layout (the refusal above was about the plan, not about resize).
    chain->resize(800, 600, 1.0);
    ASSERT_TRUE(overlay_pass->viewport().has_value());
    EXPECT_EQ(overlay_pass->viewport()->width, 400) << "the accepted surface change is exactly one statement";
}

// ============ HUD passes (top / overlay content) ============

TEST(HudPassTest, EngineDrawsPassesInOrderAndSkipsDisabled)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    // A clearing window pass (explicit content scene) below the HUD passes, as
    // a real viewer would register; HUD passes draw on top.
    auto win_content = vn::make_shared<Scene>();
    auto master_cam  = vn::make_shared<Camera>();
    PassDesc window_desc;
    window_desc.camera  = master_cam;
    window_desc.content = win_content;
    (void)vn::test::applyPassForTest(engine, std::move(window_desc), 0);

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    auto scene = vn::make_shared<Scene>();

    // Two enabled HUD passes at ascending orders plus a disabled one;
    // every HUD pass draws over the previous content (its policy clears nothing).
    PassDesc low_desc;
    low_desc.camera      = cam;
    low_desc.content     = scene;
    low_desc.attachments = AttachmentPolicy::drawOver();
    (void)vn::test::applyPassForTest(engine, std::move(low_desc), 5);

    PassDesc high_desc;
    high_desc.camera      = cam;
    high_desc.content     = scene;
    high_desc.attachments = AttachmentPolicy::drawOver();
    (void)vn::test::applyPassForTest(engine, std::move(high_desc), 10);

    PassDesc hidden_desc;
    hidden_desc.camera      = cam;
    hidden_desc.content     = scene;
    hidden_desc.attachments = AttachmentPolicy::drawOver();
    hidden_desc.enabled     = false;
    (void)vn::test::applyPassForTest(engine, std::move(hidden_desc), 7);

    const int before = backend->render_calls;
    (void)win_content->publish(); // both scenes this frame draws are published by their owner (see Scene::publish)
    (void)scene->publish();
    engine->frame();
    // Window pass + the two enabled HUD passes (the disabled one is skipped).
    EXPECT_EQ(backend->render_calls - before, 3);
}

TEST(HudPassTest, SubViewportAndClearPolicy)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->initialize();

    // A clearing window pass below the HUD pass (as a real viewer registers).
    auto win_content = vn::make_shared<Scene>();
    auto master_cam  = vn::make_shared<Camera>();
    PassDesc window_desc;
    window_desc.camera  = master_cam;
    window_desc.content = win_content;
    (void)vn::test::applyPassForTest(engine, std::move(window_desc), 0);

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    auto scene = vn::make_shared<Scene>();

    // A top pass never clears the surface it draws over.
    PassDesc hud_desc;
    hud_desc.camera        = cam;
    hud_desc.content       = scene;
    hud_desc.attachments   = AttachmentPolicy::drawOver();
    hud_desc.viewport      = Viewport{ 4, 5, 96, 96 };
    const auto hud         = vn::test::applyPassForTest(engine, std::move(hud_desc), 10);
    EXPECT_FALSE(hud->isClearEnabled());

    const int before = backend->clear_calls;
    engine->frame();
    // The HUD sub-viewport was forwarded to the backend.
    EXPECT_EQ(backend->viewport_sets, 1);
    EXPECT_EQ(backend->last_viewport[0], 4);
    EXPECT_EQ(backend->last_viewport[1], 5);
    EXPECT_EQ(backend->last_viewport[2], 96);
    EXPECT_EQ(backend->last_viewport[3], 96);
    // Only the window pass cleared (HUD clear is disabled), so exactly one
    // clear happens for this frame.
    EXPECT_EQ(backend->clear_calls - before, 1);
}

TEST(FpsOverlayTest, TheReadoutIsASingleCommandAndBlankUntilItHasAValue)
{
    // The readout is ONE geometry with ONE material, not one node per bar: a bar a digit does not light
    // is written as a bar of no area (see FpsOverlay::writePattern), so the collector sees a single
    // command whatever the digits are -- where seven nodes per digit were 7 to 21 draw commands, and
    // hiding the off ones was the only way to keep a dark "8" out of the picture. What this pins is that
    // the whole readout is one draw, that every bar is always present as vertices, and that it stays out
    // of the frame until it has a value.
    auto   overlay = vn::make_shared<FpsOverlay>();
    Camera camera;
    setupLookAtCamera(camera);

    // No measurement yet, no readout: a blank row is not collected at all (rather than collected as a
    // dark three-eights behind the number).
    EXPECT_TRUE(commandsOf(overlay->content()->root(), camera).empty());

    // Two updates: the first carries no interval (a frame rate needs two samples), the second one closes a
    // sampling WINDOW. The interval is STATED rather than slept: the overlay reads the frame context, so this case
    // no longer measures a wall clock - only that a value was published.
    auto backend                        = vn::make_shared<MockBackend>();
    overlay->rateWindow().window_seconds = 0.05;
    overlay->onFrame(FrameContext{});
    FrameContext tick;
    tick.elapsed_seconds = 0.06;
    overlay->onFrame(tick);

    const auto commands = commandsOf(overlay->content()->root(), camera);
    ASSERT_EQ(commands.size(), 1u);
    // Three digits x seven bars x six flat faces of four corners: a change rewrites WHICH of these
    // carry area, never how many exist -- which is what lets the backend serve it as one in-place
    // stream refresh instead of a geometry rebuild.
    EXPECT_EQ(commands[0].geometry->vertexCount(), 21u * 24u);
}

TEST(FpsOverlayTest, TheReadoutCameraIsShapedForTheBoxItDrawsInto)
{
    // The digit row is laid out for its own corner box, and projected by its own camera (see FpsOverlay). The box
    // is FITTED and scaled to the surface, so the shape the readout lands in is only known after a resize - and
    // the camera is given it there, because the shape of a picture is the camera's (see Camera; a pass whose
    // rectangle and camera disagree is a stretched picture, which the engine reports).
    auto overlay = vn::make_shared<FpsOverlay>();
    overlay->setSize(160, 40);
    overlay->onSurfaceResized(800, 600);

    const Viewport box = overlay->boxViewport();
    ASSERT_GT(box.height, 0);
    EXPECT_EQ(overlay->camera()->projectionType(), Camera::ProjectionType::Orthographic);
    EXPECT_DOUBLE_EQ(overlay->camera()->aspect(), static_cast<double>(box.width) / box.height);

    // A surface too narrow for the box scales BOTH sides down, and the shape the camera projects for follows it.
    overlay->onSurfaceResized(100, 600);
    const Viewport fitted = overlay->boxViewport();
    ASSERT_GT(fitted.height, 0);
    EXPECT_NE(fitted.width, box.width) << "the narrow surface really did refit the box";
    EXPECT_DOUBLE_EQ(overlay->camera()->aspect(), static_cast<double>(fitted.width) / fitted.height);

    // A surface that cannot even hold the margins is a ZERO-AREA box, not the previous rectangle left behind.
    overlay->onSurfaceResized(10, 10);
    const Viewport none = overlay->boxViewport();
    EXPECT_EQ(none.width, 0);
    EXPECT_EQ(none.height, 0);
}

TEST(FpsOverlayTest, BoxAndMarginScaleTogetherThroughThePixelRatio)
{
    auto overlay = vn::make_shared<FpsOverlay>();
    overlay->setPixelRatio(1.5);
    overlay->setSize(160, 40);
    overlay->onSurfaceResized(400, 300);

    const Viewport box = overlay->boxViewport();
    EXPECT_EQ(box.width, 240) << "the logical box side keeps its apparent size at 1.5 DPR";
    EXPECT_EQ(box.height, 60);
    EXPECT_EQ(box.x, 600 - 18 - 240) << "the shared HUD margin converts through the same ratio";
    EXPECT_EQ(box.y, 450 - 18 - 60);
    EXPECT_DOUBLE_EQ(overlay->camera()->aspect(), 240.0 / 60.0);
}

TEST(FpsOverlayTest, TheFigureAveragesFramesOverWallTimeAndPublishesAtAboutTwoHertz)
{
    // WHAT THE READOUT MEASURES: frames counted over one window of wall time, published when that window
    // closes. A constant frame time makes the figure exactly 1/dt (frames and elapsed are counted from the
    // same deltas), and ten seconds of 60 fps is twenty figures - not the ~67 the old 0.15 s repaint
    // produced.
    FpsOverlay::RateWindow sampler;
    int                    publishes = 0;
    for (int frame = 0; frame < 600; ++frame) {
        if (sampler.addFrame(1.0 / 60.0)) {
            ++publishes;
            EXPECT_DOUBLE_EQ(sampler.fps(), 60.0);
        }
    }
    EXPECT_GE(publishes, 19);
    EXPECT_LE(publishes, 21);

    // A clock that did not move is not a frame: it must not even feed the window.
    FpsOverlay::RateWindow still;
    EXPECT_FALSE(still.addFrame(0.0));
    EXPECT_DOUBLE_EQ(still.fps(), 0.0);
}

TEST(FpsOverlayTest, TheFigureIsExactlyWhatItsWindowAveraged)
{
    // THE CONTRACT: every published figure IS the average of the interval it covers - frames counted over
    // wall time, with nothing blended in. The readout exists to say what the loop really did, so a figure
    // that no interval ever had is a defect however steady it looks (the old per-frame EMA of 1/dt printed
    // 40 and 33 on a real 60 -> 30 step). This recomputes each window's true average from the same deltas
    // and demands the rate window publish exactly that, on a drag-shaped stream.
    FpsOverlay::RateWindow sampler;
    std::uint32_t          state     = 12345u; // an LCG, so the test says which stream it feeds
    int                 in_window = 0;
    double              elapsed   = 0.0;
    int                 publishes = 0;
    for (int frame = 0; frame < 600; ++frame) {
        state                = state * 1664525u + 1013904223u;
        const double roll    = static_cast<double>((state >> 8) & 0xFFFFu) / 65536.0;
        const double stretch = (roll < 0.75) ? 1.0 : ((roll < 0.95) ? 1.5 : 2.5);
        const double dt      = (1.0 / 60.0) * stretch;
        ++in_window;
        elapsed += dt;
        if (!sampler.addFrame(dt)) {
            continue;
        }
        ++publishes;
        EXPECT_DOUBLE_EQ(sampler.fps(), static_cast<double>(in_window) / elapsed) << "the figure is the window's own average, not a filtered version of it";
        in_window = 0;
        elapsed   = 0.0;
    }
    EXPECT_GE(publishes, 20); // ~two a second over ~12 s of stream
    EXPECT_LE(publishes, 26);
}

TEST(FpsOverlayTest, ARealChangeIsShownWithinOneWindowAndOnlyOneWindowMixesTwoRates)
{
    // A sustained change must not be smeared into values that never happened: 3 s at 60 fps then 3 s at
    // 30 fps publishes the 60s, ONE window that really was part 60 and part 30 (its exact average), then
    // the 30s - where the old EMA printed 40, 33, 31 before it settled.
    FpsOverlay::RateWindow sampler;
    std::vector<double>    figures;
    for (int i = 0; i < 180; ++i) {
        if (sampler.addFrame(1.0 / 60.0)) {
            figures.push_back(sampler.fps());
        }
    }
    for (int i = 0; i < 90; ++i) {
        if (sampler.addFrame(1.0 / 30.0)) {
            figures.push_back(sampler.fps());
        }
    }
    ASSERT_GT(figures.size(), 8u);

    int mixed    = 0;
    int first_30 = -1;
    int last_60  = -1;
    for (std::size_t i = 0; i < figures.size(); ++i) {
        const double figure = figures[i];
        if (figure > 30.0 + 1e-9 && figure < 60.0 - 1e-9) {
            ++mixed;
            continue;
        }
        EXPECT_TRUE(std::abs(figure - 60.0) < 1e-9 || std::abs(figure - 30.0) < 1e-9)
            << "a figure is either a rate the stream really held, or the exact mix of the one window that "
               "straddled the change - never anything else (figure: "
            << figure << ")";
        if (figure < 31.0) {
            if (first_30 < 0) {
                first_30 = static_cast<int>(i);
            }
        }
        else {
            last_60 = static_cast<int>(i);
        }
    }
    EXPECT_EQ(mixed, 1) << "only the window that straddles the change may mix the two rates";
    EXPECT_DOUBLE_EQ(figures.front(), 60.0);
    EXPECT_DOUBLE_EQ(figures.back(), 30.0);
    EXPECT_GE(last_60, 3) << "60 fps really held for 3 s: several windows must say so";
    EXPECT_LE(first_30, last_60 + 2) << "the change is shown within about one window of happening";
}

TEST(FpsOverlayTest, AStallIsReportedAtItsTrueCostNotHidden)
{
    // A 50 ms frame inside an otherwise 60 fps window is a real cost - that half-second really averaged
    // 56.25 - and the readout's job is to say so rather than hide it behind the neighbouring 60s.
    FpsOverlay::RateWindow sampler;
    for (int i = 0; i < 29; ++i) {
        sampler.addFrame(1.0 / 60.0);
    }
    ASSERT_TRUE(sampler.addFrame(0.050)) << "30 frames over 29/60 + 0.05 s is one full window";
    EXPECT_NEAR(sampler.fps(), 30.0 / (29.0 / 60.0 + 0.050), 1e-9);
    EXPECT_NEAR(sampler.fps(), 56.25, 1e-9);

    // And the next window is 60 again: the stall is not smeared forward either.
    for (int i = 0; i < 31; ++i) {
        sampler.addFrame(1.0 / 60.0);
    }
    EXPECT_NEAR(sampler.fps(), 60.0, 1e-9);
}

TEST(CameraMirrorTest, OrientationKeepsFraming)
{
    auto src = vn::make_shared<Camera>();
    src->lookAt(Vec3d(3, 4, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 4), Vec3d(0, 0, 0), Vec3d(0, 1, 0));

    applyCameraMirror(cam.get(), src.get(), MirrorMode::Orientation);

    const Vec3d sf = (src->target() - src->eye()).normalized();
    const Vec3d of = (cam->target() - cam->eye()).normalized();
    EXPECT_NEAR(of.x, sf.x, 1e-6);
    EXPECT_NEAR(of.y, sf.y, 1e-6);
    EXPECT_NEAR(of.z, sf.z, 1e-6);
    // The target kept its own framing distance.
    EXPECT_NEAR((cam->target() - cam->eye()).length(), 4.0, 1e-6);
}

TEST(CameraMirrorTest, FullViewAdoptsSourcePose)
{
    auto src = vn::make_shared<Camera>();
    src->lookAt(Vec3d(1, 2, 3), Vec3d(-1, 0, 0), Vec3d(0, 0, 1));

    auto cam = vn::make_shared<Camera>();
    cam->lookAt(Vec3d(0, 0, 9), Vec3d(0, 0, 0), Vec3d(0, 1, 0));

    applyCameraMirror(cam.get(), src.get(), MirrorMode::FullView);
    EXPECT_NEAR(cam->eye().x, src->eye().x, 1e-9);
    EXPECT_NEAR(cam->eye().y, src->eye().y, 1e-9);
    EXPECT_NEAR(cam->target().x, src->target().x, 1e-9);
    EXPECT_NEAR(cam->target().y, src->target().y, 1e-9);
}

// ============ Axes marker ============

TEST(AxesMarkerTest, TheThreeArrowsAreOneDraw)
{
    const auto marker = makeAxesMarker();
    ASSERT_NE(marker.get(), nullptr);

    // One primitive whatever the arrow count: the arrows differ by VERTEX COLOUR, not by node or by draw (see
    // makeAxesMarker), which is what lets a scene of hundreds of frames stay cheap.
    ASSERT_EQ(marker->primitiveCount(), 1u);
    // (2 + 4 * 16) shaft vertices + (3 * 16 + 1) tip vertices, three times.
    EXPECT_EQ(marker->positionCount(), 3u * 115u);
    EXPECT_EQ(marker->normalCount(), marker->positionCount());
    ASSERT_TRUE(marker->hasColors());
    EXPECT_EQ(marker->colorCount(), marker->positionCount());
    EXPECT_EQ(marker->texcoordComponents(), 0u);
    // (4 * 16) shaft triangles + (2 * 16) tip triangles, three times.
    EXPECT_EQ(marker->primitive(0)->indices.span().size(), 3u * 288u);
}

TEST(AxesMarkerTest, EveryTipReachesTheStyledLength)
{
    AxesStyle style;
    style.length = 2.0;

    const auto             marker    = makeAxesMarker(style);
    const AttributeChannel* positions = marker->buffer(attributeLocation(VertexAttribute::Position));
    ASSERT_NE(positions, nullptr);

    float max_x = 0.0f;
    float max_y = 0.0f;
    float max_z = 0.0f;
    for (const vn::math::Vec3f& vertex : positions->vec3View()) {
        max_x = std::max(max_x, vertex.x);
        max_y = std::max(max_y, vertex.y);
        max_z = std::max(max_z, vertex.z);
    }
    // Each arrow's tip is the furthest point along its own axis, and a marker is built from the style's length.
    EXPECT_NEAR(max_x, static_cast<float>(style.length), 1.0e-5);
    EXPECT_NEAR(max_y, static_cast<float>(style.length), 1.0e-5);
    EXPECT_NEAR(max_z, static_cast<float>(style.length), 1.0e-5);
}

TEST(AxesMarkerTest, EachArrowCarriesItsColour)
{
    AxesStyle style;
    style.x_color = Colorf(1.0f, 0.0f, 0.0f, 1.0f);
    style.y_color = Colorf(0.0f, 1.0f, 0.0f, 1.0f);
    style.z_color = Colorf(0.0f, 0.0f, 1.0f, 1.0f);

    const auto             marker = makeAxesMarker(style);
    const AttributeChannel* colors = marker->buffer(Geometry::kColorLocation);
    ASSERT_NE(colors, nullptr);
    ASSERT_EQ(colors->components, 4u);

    const std::span<const float> scalars = colors->scalars();
    ASSERT_GE(scalars.size(), 4u * 3u * 115u);
    // The arrows are authored in mask order, so the first vertex belongs to the X arrow and the 116th to the Y one.
    EXPECT_FLOAT_EQ(scalars[0], 1.0f);
    EXPECT_FLOAT_EQ(scalars[1], 0.0f);
    EXPECT_FLOAT_EQ(scalars[4u * 115u + 1u], 1.0f);
    EXPECT_FLOAT_EQ(scalars[8u * 115u + 2u], 1.0f);
}

TEST(AxesMarkerTest, AMaskLeavesTheOtherArrowsOut)
{
    AxesStyle style;
    style.axis_mask = kAxisX | kAxisZ;

    const auto             marker    = makeAxesMarker(style);
    ASSERT_NE(marker.get(), nullptr);
    EXPECT_EQ(marker->positionCount(), 2u * 115u);

    const AttributeChannel* positions = marker->buffer(attributeLocation(VertexAttribute::Position));
    ASSERT_NE(positions, nullptr);
    float max_y = 0.0f;
    for (const vn::math::Vec3f& vertex : positions->vec3View()) {
        max_y = std::max(max_y, vertex.y);
    }
    // Only the X and Z arrows were built: their rims reach the tip radius, never the arrow's length.
    EXPECT_LE(max_y, static_cast<float>(style.tip_radius + 1.0e-5));
}

TEST(AxesMarkerTest, AnEmptyStyleBuildsNothingToDraw)
{
    AxesStyle no_axes;
    no_axes.axis_mask = 0u;
    const auto empty = makeAxesMarker(no_axes);
    ASSERT_NE(empty.get(), nullptr);
    EXPECT_EQ(empty->positionCount(), 0u) << "a marker with no arrows is a geometry with no channels";
    EXPECT_EQ(empty->primitiveCount(), 0u) << "and therefore collects no draw";

    AxesStyle no_length;
    no_length.length = 0.0;
    EXPECT_EQ(makeAxesMarker(no_length)->positionCount(), 0u);
}

TEST(AxesMarkerTest, MarkersOfOneStyleShareTheirStreams)
{
    const auto first  = makeAxesMarker(AxesStyle{});
    const auto second = makeAxesMarker(AxesStyle{});
    ASSERT_NE(first.get(), nullptr);
    ASSERT_NE(second.get(), nullptr);
    ASSERT_NE(first.get(), second.get()) << "two placements are two nodes: a node has one parent";

    // One set of buffers serves both, so hundreds of markers upload their arrows once.
    EXPECT_EQ(first->buffer(attributeLocation(VertexAttribute::Position))->values.get(),
              second->buffer(attributeLocation(VertexAttribute::Position))->values.get());
    EXPECT_EQ(first->primitive(0)->indices.values.get(), second->primitive(0)->indices.values.get());

    // A different style is a different marker.
    AxesStyle other;
    other.segments  = 8;
    const auto third = makeAxesMarker(other);
    EXPECT_NE(first->buffer(attributeLocation(VertexAttribute::Position))->values.get(),
              third->buffer(attributeLocation(VertexAttribute::Position))->values.get());

    // The DRAW is not shared: hiding one marker leaves the other alone.
    first->setVisible(false);
    EXPECT_TRUE(second->isVisible());
}

// ============ AxisGizmo ============

TEST(AxisGizmoTest, BuildsOneAxesMarker)
{
    auto gizmo = vn::make_shared<AxisGizmo>();
    ASSERT_NE(gizmo->content(), nullptr);

    // ONE geometry and ONE draw for the whole marker: the arrows differ by vertex colour, not by node. What the gizmo
    // adds to it is the camera and the box.
    const auto* content = dynamic_cast<const Group*>(gizmo->content()->root().get());
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->children().size(), 1u);

    const auto* marker = dynamic_cast<const Geometry*>(content->children().front().get());
    ASSERT_NE(marker, nullptr);
    EXPECT_EQ(marker->primitiveCount(), 1u);
    EXPECT_TRUE(marker->hasColors());
    EXPECT_NE(gizmo->camera(), nullptr);
    // A HUD overlay draws over the main content: what says so is the DECLARATION that shows it (no clear, depth
    // disabled), which the build writes - see PassChainTest.TheHudOverlaysAreDeclarationsToo.
}

TEST(AxisGizmoTest, TheMarkerCarriesItsOwnLightRig)
{
    auto gizmo = vn::make_shared<AxisGizmo>();
    ASSERT_NE(gizmo->content(), nullptr);

    // A marker is shaded by the gizmo's OWN rig, not by the host's scene and not by the backends' flat fallback: an
    // ambient floor plus one directional key light (see AxisGizmo).
    const std::vector<sptr<Light>>& lights = gizmo->content()->lights();
    ASSERT_EQ(lights.size(), 2u);
    const auto key_light = std::find_if(lights.begin(), lights.end(), [](const sptr<Light>& light) { return light->hasDirection(); });
    ASSERT_NE(key_light, lights.end());
    const auto ambient_light = std::find_if(lights.begin(), lights.end(), [](const sptr<Light>& light) { return !light->hasDirection(); });
    ASSERT_NE(ambient_light, lights.end());
    EXPECT_GT((*ambient_light)->intensity(), 0.0f) << "an arrow must stay readable where the key light does not reach";
    EXPECT_GT((*key_light)->intensity(), 0.0f);

    // The key light is locked to the camera: mirroring a view from -Z makes it travel towards +Z, so the side the
    // camera sees is the lit one at every orbit.
    auto src = vn::make_shared<Camera>();
    src->lookAt(Vec3d(0.0, 0.0, -10.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    gizmo->setSourceCamera(src);
    gizmo->onFrame(FrameContext{});

    const Vec3d direction = (*key_light)->direction();
    EXPECT_NEAR(direction.x, 0.0, 1.0e-9);
    EXPECT_NEAR(direction.y, 0.0, 1.0e-9);
    EXPECT_NEAR(direction.z, 1.0, 1.0e-9);
}

TEST(AxisGizmoTest, ViewportPlacedBottomLeft)
{
    auto gizmo = vn::make_shared<AxisGizmo>();
    gizmo->onSurfaceResized(800, 600);

    const Viewport vp = gizmo->boxViewport();
    EXPECT_EQ(vp.width, kAxisGizmoBoxSize);
    EXPECT_EQ(vp.height, kAxisGizmoBoxSize);
    EXPECT_EQ(vp.x, 12);
    EXPECT_EQ(vp.y, 600 - 12 - kAxisGizmoBoxSize);
    // The box is square, so the camera that frames the marker is projected for a square picture - stated where the
    // camera is made (see Camera and AxisGizmo's constructor) rather than derived from this rectangle later.
    EXPECT_DOUBLE_EQ(gizmo->camera()->aspect(), 1.0);
}

TEST(AxisGizmoTest, BoxAndMarginScaleTogetherThroughThePixelRatio)
{
    auto gizmo = vn::make_shared<AxisGizmo>();
    gizmo->setPixelRatio(1.5);
    gizmo->onSurfaceResized(400, 300);

    const Viewport vp = gizmo->boxViewport();
    EXPECT_EQ(vp.width, kAxisGizmoBoxSize * 3 / 2) << "the logical box side keeps its apparent size at 1.5 DPR";
    EXPECT_EQ(vp.height, kAxisGizmoBoxSize * 3 / 2);
    EXPECT_EQ(vp.x, 18) << "the shared HUD margin converts through the same ratio";
    EXPECT_EQ(vp.y, 450 - 18 - kAxisGizmoBoxSize * 3 / 2);
}

TEST(AxisGizmoTest, FramingWindowIsCentredAndStaysFixedWhileOrbiting)
{
    auto gizmo = vn::make_shared<AxisGizmo>();
    const auto* content = dynamic_cast<const Group*>(gizmo->content()->root().get());
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->children().size(), 1u);
    const auto* marker = dynamic_cast<const Geometry*>(content->children().front().get());
    ASSERT_NE(marker, nullptr);
    const AttributeChannel* positions = marker->buffer(0);
    ASSERT_NE(positions, nullptr);
    double max_radius = 0.0;
    for (const vn::math::Vec3f& vertex : positions->vec3View()) {
        const double x = static_cast<double>(vertex.x);
        const double y = static_cast<double>(vertex.y);
        const double z = static_cast<double>(vertex.z);
        max_radius     = std::max(max_radius, std::sqrt(x * x + y * y + z * z));
    }

    const auto window = gizmo->camera()->orthographicWindow();
    ASSERT_TRUE(window.has_value());
    EXPECT_DOUBLE_EQ(window->width(), window->height());
    EXPECT_DOUBLE_EQ(window->left, -window->right) << "the fixed centred window keeps the marker origin steady while orbiting";
    EXPECT_DOUBLE_EQ(window->bottom, -window->top);
    EXPECT_GT(window->width() * 0.5, max_radius) << "the window contains the whole marker";
    EXPECT_LE(window->width() * 0.5, max_radius * 1.02) << "the framing is tight to the marker's bounding radius";

    auto src = vn::make_shared<Camera>();
    src->lookAt(Vec3d(2.0, 3.0, 6.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 0.0, 1.0));
    gizmo->setSourceCamera(src);
    gizmo->onFrame(FrameContext{});
    const auto window_after = gizmo->camera()->orthographicWindow();
    ASSERT_TRUE(window_after.has_value());
    EXPECT_DOUBLE_EQ(window_after->left, window->left);
    EXPECT_DOUBLE_EQ(window_after->right, window->right);
    EXPECT_DOUBLE_EQ(window_after->bottom, window->bottom);
    EXPECT_DOUBLE_EQ(window_after->top, window->top);
}

TEST(AxisGizmoTest, ASurfaceTooSmallForTheBoxNeverYieldsANegativeViewport)
{
    // A window mid-layout can be smaller than the corner box plus its margins: a surface 24 logical pixels tall
    // leaves no room after both margins. "No room" must be spelled as a zero-area rectangle - the backend's
    // empty-rectangle rule then skips the draw packet - never as a negative one.
    auto gizmo = vn::make_shared<AxisGizmo>();
    gizmo->onSurfaceResized(100, 24);

    const Viewport vp = gizmo->boxViewport();
    EXPECT_EQ(vp.width, 0);
    EXPECT_EQ(vp.height, 0);

    // THE WIDTH CLAMPS TOO: the box is square and anchored bottom-left, so 80 logical pixels minus both margins leaves 56
    // pixels of side - the old height-only clamp kept 128 and pushed the right edge outside the surface.
    gizmo->onSurfaceResized(80, 200);
    const Viewport narrow = gizmo->boxViewport();
    EXPECT_EQ(narrow.width, 56);
    EXPECT_EQ(narrow.height, 56);
    EXPECT_EQ(narrow.x, 12);
    EXPECT_EQ(narrow.y, 200 - 12 - 56);

    // A surface that DOES fit the box in both directions still gets the full box.
    gizmo->onSurfaceResized(200, 200);
    const Viewport fitted = gizmo->boxViewport();
    EXPECT_EQ(fitted.width, kAxisGizmoBoxSize);
    EXPECT_EQ(fitted.height, kAxisGizmoBoxSize);
    EXPECT_EQ(fitted.y, 200 - 12 - kAxisGizmoBoxSize);

    // A degenerate surface clears the old rectangle instead of leaving it standing.
    gizmo->onSurfaceResized(0, 200);
    EXPECT_EQ(gizmo->boxViewport().width, 0);
    EXPECT_EQ(gizmo->boxViewport().height, 0);
}

TEST(AxisGizmoTest, OrientationMirrorTracksSource)
{
    auto gizmo = vn::make_shared<AxisGizmo>();
    auto src   = vn::make_shared<Camera>();
    src->lookAt(Vec3d(2, 3, 6), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    gizmo->setSourceCamera(src);
    // The mirror is applied by update() (the hook the declaration that shows the gizmo calls); no backend is
    // needed to observe the framing camera update.
    gizmo->onFrame(FrameContext{});

    const sptr<Camera> cam = gizmo->camera();
    const Vec3d sf  = (src->target() - src->eye()).normalized();
    const Vec3d cf  = (cam->target() - cam->eye()).normalized();
    EXPECT_NEAR(cf.x, sf.x, 1e-6);
    EXPECT_NEAR(cf.y, sf.y, 1e-6);
    EXPECT_NEAR(cf.z, sf.z, 1e-6);
}

// ============ RenderPass program override ============

TEST(RenderPassTest, ProgramOverrideReplacesEffectiveProgram)
{
    // A single visible triangle with no per-geometry program.
    auto geometry = geometryOf(*makeUnitTriangle());
    geometry->setMaterial(vn::make_shared<Material>());
    auto group = vn::make_shared<Group>();
    group->addChild(geometry);
    auto scene = vn::make_shared<Scene>();
    scene->setRoot(group);

    auto camera = vn::make_shared<Camera>();
    camera->lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    camera->setPerspective(45.0, 0.1, 100.0);

    auto backend = vn::make_shared<MockBackend>();

    // Without an override each command keeps its effective (per-geometry)
    // program; here it is null (no program set).
    PassDesc pass_desc;
    pass_desc.camera = camera;
    RenderPass pass;
    vn::graphics::detail::PassNode::adopt(pass, std::move(pass_desc));
    vn::graphics::detail::executeSinglePass(pass, scene.get(), backend.get());
    ASSERT_EQ(backend->last_programs.size(), 1u);
    EXPECT_EQ(backend->last_programs[0], nullptr);

    // A pass-level override forces every command onto one program, so the
    // same content scene can be re-rendered with a different shader.
    auto override_program = vn::make_shared<ShaderProgram>();
    PassDesc override_desc;
    override_desc.camera  = camera;
    override_desc.program = override_program;
    RenderPass overridden;
    vn::graphics::detail::PassNode::adopt(overridden, std::move(override_desc));
    EXPECT_EQ(overridden.program(), override_program.get());
    vn::graphics::detail::executeSinglePass(overridden, scene.get(), backend.get());
    ASSERT_EQ(backend->last_programs.size(), 1u);
    EXPECT_EQ(backend->last_programs[0], override_program->description());
}

// ============ RenderBackendRegistry ============

namespace
{

/**
 * @brief A named factory producing a MockBackend for registry tests.
 */
class MockBackendFactory : public RenderBackendFactory {
  public:
    MockBackendFactory() = default;

    explicit MockBackendFactory(const vn::String& name)
      : name_(name)
    {}

    RenderBackendInfo info() const override
    {
        const auto name = name_.empty() ? u8"mock3" : name_;
        return RenderBackendInfo{ name, name, u8"mock backend", u8"1.0.0", u8"test", RenderApi::Vulkan | RenderApi::OpenGL3 };
    }

    vn::sptr<RenderBackend> create(const DeviceDesc& desc) override
    {
        // The description is the CREATION INPUT (see DeviceDesc): a mock records what it was asked for, so the
        // registry's forwarding can be asserted rather than assumed.
        last_desc = desc;
        ++created;
        return vn::make_shared<MockBackend>();
    }

    DeviceDesc last_desc{};
    int        created{ 0 };

  private:
    vn::String name_;
};

/**
 * @brief A factory that queries the registry from its own virtual calls: the registry must not hold its lock across
 *        host code, or the query deadlocks against the very call that is asking.
 */
class RegistryQueryingFactory : public RenderBackendFactory {
  public:
    RenderBackendInfo info() const override
    {
        queried_in_info = RenderBackendRegistry::instance().has(u8"mockQuery");
        return RenderBackendInfo{ u8"mockQuery", u8"mockQuery", u8"querying backend", u8"1.0.0", u8"test", RenderApi::Vulkan };
    }

    vn::sptr<RenderBackend> create(const DeviceDesc&) override
    {
        const auto& registry = RenderBackendRegistry::instance();
        queried_in_create    = registry.has(u8"mockQuery") && !registry.names().empty() && !registry.entries().empty();
        return vn::make_shared<MockBackend>();
    }

    mutable bool queried_in_info{ false };
    bool         queried_in_create{ false };
};

} // namespace

TEST(RenderBackendRegistryTest, RegisterAndCreateByName)
{
    auto&                     registry = RenderBackendRegistry::instance();
    static MockBackendFactory factory(u8"mock");

    ASSERT_EQ(registry.registerFactory(&factory, ::vineRenderBackendAbi()), BackendRegistrationResult::Ok);
    EXPECT_TRUE(registry.has(u8"mock"));

    auto backend = registry.create(u8"mock");
    ASSERT_NE(backend, nullptr);

    // Unknown names return null.
    EXPECT_EQ(registry.create(u8"nope"), nullptr);
    EXPECT_FALSE(registry.has(u8"nope"));
}

TEST(RenderBackendRegistryTest, TheDescriptionReachesTheFactory)
{
    auto&                     registry = RenderBackendRegistry::instance();
    static MockBackendFactory factory(u8"mockdesc");
    ASSERT_EQ(registry.registerFactory(&factory, ::vineRenderBackendAbi()), BackendRegistrationResult::Ok);

    // A device is created FOR something (see DeviceDesc): the registry hands the description to the factory that
    // builds it, unchanged, and a factory that is asked twice is told twice.
    DeviceDesc desc;
    desc.presentation  = DevicePresentation::Handle;
    int window         = 0;
    desc.native_handle = vn::windowing::NativeWindowHandle{ &window, vn::windowing::NativeApi::Xlib };

    const auto backend = registry.create(u8"mockdesc", desc);
    ASSERT_NE(backend, nullptr);
    EXPECT_EQ(factory.created, 1);
    EXPECT_EQ(factory.last_desc.presentation, DevicePresentation::Handle);
    EXPECT_EQ(factory.last_desc.native_handle, desc.native_handle);
    EXPECT_EQ(factory.last_desc.native_handle.value, static_cast<void*>(&window));
    EXPECT_EQ(factory.last_desc.native_handle.api, vn::windowing::NativeApi::Xlib);

    // The default is the shape a host that says nothing gets: asked for, but with no window named.
    const auto plain = registry.create(u8"mockdesc");
    ASSERT_NE(plain, nullptr);
    EXPECT_EQ(factory.created, 2);
    EXPECT_EQ(factory.last_desc.presentation, DevicePresentation::Probe);
    EXPECT_FALSE(factory.last_desc.native_handle.isValid());
}

TEST(RenderBackendRegistryTest, EnumerateNames)
{
    auto&                     registry = RenderBackendRegistry::instance();
    static MockBackendFactory factory(u8"mock2");
    ASSERT_EQ(registry.registerFactory(&factory, ::vineRenderBackendAbi()), BackendRegistrationResult::Ok);

    const auto names = registry.names();
    EXPECT_FALSE(names.empty());
    const bool found = std::find(names.begin(), names.end(), u8"mock2") != names.end();
    EXPECT_TRUE(found);
}

TEST(RenderBackendRegistryTest, EnumerateEntries)
{
    auto&                     registry = RenderBackendRegistry::instance();
    static MockBackendFactory factory(u8"mock4");
    ASSERT_EQ(registry.registerFactory(&factory, ::vineRenderBackendAbi()), BackendRegistrationResult::Ok);

    const auto entries = registry.entries();
    EXPECT_FALSE(entries.empty());

    // Iterate and query each registered backend by name/metadata.
    bool found = false;
    for (const auto& entry : entries) {
        if (entry.info.name == u8"mock4") {
            found = true;
            EXPECT_NE(entry.factory, nullptr);
            EXPECT_EQ(entry.factory->name(), u8"mock4");
            EXPECT_FALSE(entry.info.description.empty());
            EXPECT_TRUE(vn::testFlag(entry.info.api_flags, RenderApi::Vulkan));
            EXPECT_TRUE(vn::testFlag(entry.info.api_flags, RenderApi::OpenGL3));
            EXPECT_EQ(renderApiToString(entry.info.api_flags), u8"vulkan | opengl3");
        }
    }
    EXPECT_TRUE(found);
}

TEST(RenderBackendRegistryTest, AFactoryMayQueryTheRegistryWhileItsVirtualCallsRun)
{
    auto&                          registry = RenderBackendRegistry::instance();
    static RegistryQueryingFactory factory;
    ASSERT_EQ(registry.registerFactory(&factory, ::vineRenderBackendAbi()), BackendRegistrationResult::Ok);

    const auto entries = registry.entries();
    const auto found   = std::find_if(entries.begin(), entries.end(), [](const RenderBackendRegistry::Entry& entry) {
        return entry.info.name == u8"mockQuery";
    });
    ASSERT_NE(found, entries.end());
    EXPECT_TRUE(factory.queried_in_info) << "entries() held the registry lock across the factory's info()";

    const auto backend = registry.create(u8"mockQuery");
    ASSERT_NE(backend, nullptr);
    EXPECT_TRUE(factory.queried_in_create) << "create() held the registry lock across the factory's create()";
}

TEST(RenderBackendRegistryTest, RegistrarSelfRegisters)
{
    auto& registry = RenderBackendRegistry::instance();
    // Static: the registrar's embedded factory must outlive the process, as
    // the registry keeps a raw pointer to it.
    static RenderBackendRegistry::Registrar<MockBackendFactory> registrar;
    // The registrar's constructor self-registers; the factory is embedded.
    EXPECT_TRUE(registry.has(u8"mock3"));
}

TEST(RenderBackendRegistryTest, TheAbiRuleIsEquality)
{
    const RenderBackendAbi same{ VN_RENDER_BACKEND_ABI_VERSION, "1.0.0" };
    const RenderBackendAbi older{ VN_RENDER_BACKEND_ABI_VERSION - 1u, "0.9.0" };
    const RenderBackendAbi newer{ VN_RENDER_BACKEND_ABI_VERSION + 1u, "1.1.0" };

    EXPECT_TRUE(isRenderBackendAbiCompatible(&same));
    EXPECT_FALSE(isRenderBackendAbiCompatible(&older)) << "an older module is as unusable as a newer one";
    EXPECT_FALSE(isRenderBackendAbiCompatible(&newer));
    EXPECT_FALSE(isRenderBackendAbiCompatible(nullptr)) << "a module that states nothing cannot be trusted";
}

TEST(RenderBackendRegistryTest, ABackendBuiltAgainstAnotherRevisionIsRefused)
{
    auto&                         registry = RenderBackendRegistry::instance();
    static MockBackendFactory     factory(u8"mockAbiOther");
    static const RenderBackendAbi other{ VN_RENDER_BACKEND_ABI_VERSION + 1u, "0.0.0-other" };

    // Refused BEFORE the factory is asked anything: a stale module's vtable and RenderBackendInfo layout are the
    // reason the gate exists, so not even its name may be read out of it.
    EXPECT_EQ(registry.registerFactory(&factory, &other), BackendRegistrationResult::AbiMismatch);
    EXPECT_FALSE(registry.has(u8"mockAbiOther"));
    EXPECT_EQ(factory.created, 0);
}

TEST(RenderBackendRegistryTest, ABackendThatStatesNoRevisionIsRefused)
{
    auto&                     registry = RenderBackendRegistry::instance();
    static MockBackendFactory factory(u8"mockAbiMissing");

    // The one-argument overload is what a module built before the rule calls: it must RESOLVE and answer, so the
    // host gets a sentence instead of a symbol-lookup abort inside that module's own load.
    EXPECT_EQ(registry.registerFactory(&factory), BackendRegistrationResult::AbiMissing);
    EXPECT_FALSE(registry.has(u8"mockAbiMissing"));
}

TEST(RenderBackendRegistryTest, ARefusedBackendIsReportedOnTheRegistriesRoute)
{
    auto&                         registry = RenderBackendRegistry::instance();
    std::vector<RenderDiagnostic> reported;
    registry.diagnostics().setSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });
    const std::uint64_t before = registry.diagnostics().total();

    static MockBackendFactory       factory(u8"mockAbiReported");
    static const RenderBackendAbi   other{ VN_RENDER_BACKEND_ABI_VERSION + 1u, "0.0.0-other" };
    const BackendRegistrationResult result = registry.registerFactory(&factory, &other);

    // Cleared before any assertion: the route is process-wide, and a failing expectation must not leave a sink that
    // captures a local behind for the next test.
    registry.diagnostics().setSink({});

    ASSERT_EQ(result, BackendRegistrationResult::AbiMismatch);
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported[0].code, String(u8"engine.backend.abi_mismatch"));
    EXPECT_EQ(reported[0].severity, DiagnosticSeverity::Error) << "a backend that never joined is the whole picture";
    EXPECT_TRUE(reported[0].subject.empty()) << "naming the backend would mean calling the module we just refused";
    EXPECT_NE(reported[0].message.find(u8"Rebuild that backend module"), String::npos) << "the sentence says what to do";
    EXPECT_EQ(registry.diagnostics().total(), before + 1u);
}

TEST(StateNodeTest, NewNodeHasNoState)
{
    StateNode state;
    EXPECT_FALSE(state.hasRenderState());
    EXPECT_TRUE(state.renderState().empty());
    EXPECT_FALSE(state.depth().has_value());
    EXPECT_FALSE(state.cullMode().has_value());
    EXPECT_FALSE(state.blend().has_value());
    EXPECT_FALSE(state.polygonMode().has_value());
    EXPECT_FALSE(state.pointSize().has_value());
    EXPECT_FALSE(state.lineWidth().has_value());
}

TEST(StateNodeTest, TopologyIsNotStateAtAll)
{
    // It used to be a subtree override; it is the PRIMITIVE's fact now (see Primitive.hpp), because it says
    // how a draw consumes its vertex/index data. A StateNode contributes the state items only, so the
    // resolved command reports the topology BESIDE the state - and the content-only spelling has no topology
    // to guess, which is what makes it a value a tool may use without inventing a data fact.
    const ResolvedCommandState resolved = resolveRenderState(RenderState{}, PassRenderState{}, Topology::Lines);
    EXPECT_EQ(resolved.topology, Topology::Lines) << "the data's word is what resolves";

    RenderState authored;
    authored.cullMode = CullMode::Back;
    EXPECT_EQ(applyStateDefaults(authored), resolveRenderState(authored, PassRenderState{}, Topology::Triangles).state)
        << "the state half is the same value either way; only the assembly has no content layer";
}

TEST(StateNodeTest, TheTransparencyClassOpensTheDefaultBlendAndAnAuthoredBlendWins)
{
    // the sort's answer (DrawItem::isTransparent) opens the documented default pair for content that
    // authored no blend, so the queue that ORDERS a draw and the state that RASTERISES it ask one question. An
    // AUTHORED blend - enabled or disabled - keeps its word, because it is a decision, not an omission.
    const ResolvedCommandState faded = resolveRenderState(RenderState{}, PassRenderState{}, Topology::Triangles, true);
    EXPECT_TRUE(faded.state.blend.enabled) << "the transparent queue is drawn blended";
    EXPECT_EQ(faded.state.blend.src, BlendFactor::SrcAlpha);
    EXPECT_EQ(faded.state.blend.dst, BlendFactor::OneMinusSrcAlpha);

    const ResolvedCommandState opaque_draw = resolveRenderState(RenderState{}, PassRenderState{}, Topology::Triangles);
    EXPECT_FALSE(opaque_draw.state.blend.enabled) << "the opaque queue writes its fragment unchanged";

    RenderState refused;
    refused.blend = BlendState{ false, BlendFactor::One, BlendFactor::Zero };
    EXPECT_FALSE(resolveRenderState(refused, PassRenderState{}, Topology::Triangles, true).state.blend.enabled)
        << "an explicit disable is the content's word";

    RenderState additive;
    additive.blend = BlendState{ true, BlendFactor::One, BlendFactor::One };
    const ResolvedCommandState added = resolveRenderState(additive, PassRenderState{}, Topology::Triangles, true);
    EXPECT_TRUE(added.state.blend.enabled);
    EXPECT_EQ(added.state.blend.src, BlendFactor::One) << "the content's own pair survives";
    EXPECT_EQ(added.state.blend.dst, BlendFactor::One);

    // The content-only spelling answers the same STATE half (see applyStateDefaults), which is what a tool that has
    // no pass to draw with reads.
    EXPECT_EQ(applyStateDefaults(RenderState{}, true), faded.state);
}

TEST(StateNodeTest, SettersAndClears)
{
    StateNode state;

    const DepthState depth;
    state.setDepth(depth);
    EXPECT_TRUE(state.hasRenderState());
    ASSERT_TRUE(state.depth().has_value());
    EXPECT_EQ(*state.depth(), depth);

    state.clearDepth();
    EXPECT_FALSE(state.depth().has_value());
    EXPECT_FALSE(state.hasRenderState());

    state.setCullMode(CullMode::Front);
    state.setPolygonMode(PolygonMode::Line);
    ASSERT_TRUE(state.cullMode().has_value());
    ASSERT_TRUE(state.polygonMode().has_value());
    EXPECT_EQ(*state.cullMode(), CullMode::Front);
    EXPECT_EQ(*state.polygonMode(), PolygonMode::Line);

    state.clearCullMode();
    EXPECT_FALSE(state.cullMode().has_value());
    EXPECT_TRUE(state.polygonMode().has_value());

    BlendState blend;
    blend.enabled = true;
    blend.src     = BlendFactor::SrcColor;
    state.setBlend(blend);
    ASSERT_TRUE(state.blend().has_value());
    EXPECT_TRUE(state.blend()->enabled);
    EXPECT_EQ(state.blend()->src, BlendFactor::SrcColor);

    // clearRenderState() resets every item at once.
    state.clearRenderState();
    EXPECT_FALSE(state.hasRenderState());
    EXPECT_FALSE(state.blend().has_value());
    EXPECT_FALSE(state.polygonMode().has_value());
}

TEST(StateNodeTest, ReStatingTheSameValueIsNotAContentChange)
{
    StateNode state;
    const auto unchanged = [&state](const char* what, const auto& mutate) {
        const std::uint64_t before = state.contentEpoch();
        mutate();
        EXPECT_EQ(state.contentEpoch(), before) << what << " should not bump the content epoch";
    };
    const auto changed = [&state](const char* what, const auto& mutate) {
        const std::uint64_t before = state.contentEpoch();
        mutate();
        EXPECT_GT(state.contentEpoch(), before) << what << " should bump the content epoch";
    };

    const DepthState depth{ true, true, CompareOp::Less };
    unchanged("clearing an unset depth", [&] { state.clearDepth(); });
    changed("setting depth", [&] { state.setDepth(depth); });
    unchanged("re-setting the same depth", [&] { state.setDepth(depth); });
    changed("clearing depth", [&] { state.clearDepth(); });
    unchanged("clearing depth again", [&] { state.clearDepth(); });

    unchanged("clearing an unset cull mode", [&] { state.clearCullMode(); });
    changed("setting cull mode", [&] { state.setCullMode(CullMode::Back); });
    unchanged("re-setting the same cull mode", [&] { state.setCullMode(CullMode::Back); });
    changed("clearing cull mode", [&] { state.clearCullMode(); });
    unchanged("clearing cull mode again", [&] { state.clearCullMode(); });

    const BlendState blend{ true, BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha };
    changed("setting blend", [&] { state.setBlend(blend); });
    unchanged("re-setting the same blend", [&] { state.setBlend(blend); });
    changed("clearing blend", [&] { state.clearBlend(); });
    unchanged("clearing blend again", [&] { state.clearBlend(); });

    changed("setting polygon mode", [&] { state.setPolygonMode(PolygonMode::Line); });
    unchanged("re-setting the same polygon mode", [&] { state.setPolygonMode(PolygonMode::Line); });
    changed("clearing polygon mode", [&] { state.clearPolygonMode(); });
    unchanged("clearing polygon mode again", [&] { state.clearPolygonMode(); });

    const PolygonOffset offset{ 1.0F, 2.0F };
    changed("setting polygon offset", [&] { state.setPolygonOffset(offset); });
    unchanged("re-setting the same polygon offset", [&] { state.setPolygonOffset(offset); });
    changed("clearing polygon offset", [&] { state.clearPolygonOffset(); });
    unchanged("clearing polygon offset again", [&] { state.clearPolygonOffset(); });

    changed("setting point size", [&] { state.setPointSize(4.0F); });
    unchanged("re-setting the same point size", [&] { state.setPointSize(4.0F); });
    changed("clearing point size", [&] { state.clearPointSize(); });
    unchanged("clearing point size again", [&] { state.clearPointSize(); });

    changed("setting line width", [&] { state.setLineWidth(2.0F); });
    unchanged("re-setting the same line width", [&] { state.setLineWidth(2.0F); });
    changed("clearing line width", [&] { state.clearLineWidth(); });
    unchanged("clearing line width again", [&] { state.clearLineWidth(); });

    changed("setting depth before clearRenderState", [&] { state.setDepth(depth); });
    changed("clearRenderState", [&] { state.clearRenderState(); });
    unchanged("clearRenderState on an empty state", [&] { state.clearRenderState(); });

    auto program = vn::make_shared<ShaderProgram>();
    changed("setting program", [&] { state.setProgram(program); });
    unchanged("re-setting the same program", [&] { state.setProgram(program); });
    changed("clearing program", [&] { state.clearProgram(); });
    unchanged("clearing program again", [&] { state.clearProgram(); });

    auto material = vn::make_shared<Material>();
    changed("setting material", [&] { state.setMaterial(material); });
    unchanged("re-setting the same material", [&] { state.setMaterial(material); });
    changed("clearing material", [&] { state.clearMaterial(); });
    unchanged("clearing material again", [&] { state.clearMaterial(); });
}

TEST(NodeTest, ReStatingTheSameValueIsNotAContentChange)
{
    auto node = vn::make_shared<Node>();
    const std::uint64_t initial = node->contentEpoch();
    node->setVisible(true);
    EXPECT_EQ(node->contentEpoch(), initial) << "the default visibility re-stated is not an edit";
    node->setOpacity(1.0F);
    EXPECT_EQ(node->contentEpoch(), initial) << "the default opacity re-stated is not an edit";
    node->setOpacity(2.0F);
    EXPECT_EQ(node->contentEpoch(), initial) << "a clamped value equal to the current one is not an edit";
    node->clearDrawOrder();
    EXPECT_EQ(node->contentEpoch(), initial) << "clearing an unset draw order is not an edit";

    node->setDrawOrder(3);
    EXPECT_GT(node->contentEpoch(), initial);
    const std::uint64_t ordered = node->contentEpoch();
    node->setDrawOrder(3);
    EXPECT_EQ(node->contentEpoch(), ordered);
    node->clearDrawOrder();
    EXPECT_GT(node->contentEpoch(), ordered);
    const std::uint64_t cleared = node->contentEpoch();
    node->clearDrawOrder();
    EXPECT_EQ(node->contentEpoch(), cleared);
}

TEST(StateNodeTest, ThePointSizeIsStateForTheContentAndDataForTheBackend)
{
    // The point size is authored like every other state item (it inherits from an enclosing StateNode and the
    // pass may override it), but its DESTINATION is the draw block rather than the pipeline: a point's size is
    // a vertex-shader output, so two sizes must not become two pipeline variants.
    StateNode node;
    node.setPointSize(3.0F);
    ASSERT_TRUE(node.pointSize().has_value());
    EXPECT_FLOAT_EQ(*node.pointSize(), 3.0F);
    EXPECT_TRUE(node.hasRenderState());

    // Nothing authored: the documented default of one pixel.
    const ResolvedCommandState defaults = resolveRenderState(RenderState{}, PassRenderState{}, Topology::Points);
    EXPECT_FLOAT_EQ(defaults.state.pointSize, 1.0F);

    // The content's own word, and the ONE item that does not enter the dynamic state (the backend ships it in
    // the draw block, see packDrawBlock).
    const ResolvedCommandState authored = resolveRenderState(node.renderState(), PassRenderState{}, Topology::Points);
    EXPECT_FLOAT_EQ(authored.state.pointSize, 3.0F);

    // The pass OVERRIDE wins - "show me this scene as points" has to be able to size them.
    PassRenderState viewing;
    viewing.pointSize                     = 5.0F;
    const ResolvedCommandState overridden = resolveRenderState(node.renderState(), viewing, Topology::Points);
    EXPECT_FLOAT_EQ(overridden.state.pointSize, 5.0F);

    // A non-positive size is raised to one pixel from EITHER side: "0" must not become a second way to hide
    // geometry, and no device accepts a zero point size.
    StateNode zero;
    zero.setPointSize(0.0F);
    EXPECT_FLOAT_EQ(resolveRenderState(zero.renderState(), PassRenderState{}, Topology::Points).state.pointSize, 1.0F);
    PassRenderState zero_pass;
    zero_pass.pointSize = -4.0F;
    EXPECT_FLOAT_EQ(resolveRenderState(RenderState{}, zero_pass, Topology::Points).state.pointSize, 1.0F);

    // Saving and clearing round-trip through the block the fold reads.
    node.clearPointSize();
    EXPECT_FALSE(node.pointSize().has_value());
    EXPECT_FALSE(node.hasRenderState());
}

TEST(StateNodeTest, TheLineWidthIsStateForTheContentAndDynamicStateForTheBackend)
{
    // A CAD drawing states widths per layer (content) and the viewer may thicken every line (pass override).
    // Unlike the point size, the width IS API state - dynamic state - so it also never recompiles a pipeline,
    // and it does NOT widen a wireframe's edges (see PolygonMode::Line).
    StateNode node;
    node.setLineWidth(2.5F);
    ASSERT_TRUE(node.lineWidth().has_value());
    EXPECT_FLOAT_EQ(*node.lineWidth(), 2.5F);

    const ResolvedCommandState defaults = resolveRenderState(RenderState{}, PassRenderState{}, Topology::Lines);
    EXPECT_FLOAT_EQ(defaults.state.lineWidth, 1.0F);

    const ResolvedCommandState authored = resolveRenderState(node.renderState(), PassRenderState{}, Topology::Lines);
    EXPECT_FLOAT_EQ(authored.state.lineWidth, 2.5F);

    PassRenderState viewing;
    viewing.lineWidth                     = 4.0F;
    const ResolvedCommandState overridden = resolveRenderState(node.renderState(), viewing, Topology::Lines);
    EXPECT_FLOAT_EQ(overridden.state.lineWidth, 4.0F);

    // A hairlines request resolves to one pixel from either side, never to zero.
    StateNode hairline;
    hairline.setLineWidth(0.25F);
    EXPECT_FLOAT_EQ(resolveRenderState(hairline.renderState(), PassRenderState{}, Topology::Lines).state.lineWidth, 1.0F);

    node.clearLineWidth();
    EXPECT_FALSE(node.lineWidth().has_value());
    EXPECT_FALSE(node.hasRenderState());
}

TEST(StateNodeTest, ResolveAppliesDefaults)
{
    const ResolvedRenderState fallback = applyStateDefaults(RenderState());
    EXPECT_TRUE(fallback.depth.test);
    EXPECT_TRUE(fallback.depth.write);
    EXPECT_EQ(fallback.depth.compare, CompareOp::Less);
    EXPECT_EQ(fallback.cullMode, CullMode::None);
    EXPECT_FALSE(fallback.blend.enabled);
    EXPECT_EQ(fallback.polygonMode, PolygonMode::Fill);
    // There is no topology assertion here: the content-only spelling has no assembly to answer (it is the
    // data's fact, see ResolvedCommandState::topology).
    EXPECT_TRUE(fallback.polygonOffset.isZero()) << "no offset unless the content states one";

    RenderState partial;
    partial.cullMode                   = CullMode::Back;
    partial.polygonMode                = PolygonMode::Line;
    const ResolvedRenderState resolved = applyStateDefaults(partial);
    EXPECT_EQ(resolved.cullMode, CullMode::Back);
    EXPECT_EQ(resolved.polygonMode, PolygonMode::Line);
    EXPECT_TRUE(resolved.depth.test);
    EXPECT_TRUE(resolved.depth.write);
}

TEST(StateNodeTest, FoldInheritsFromAncestorStateNode)
{
    auto root = vn::make_shared<StateNode>();
    root->setCullMode(CullMode::Back);
    root->setPolygonMode(PolygonMode::Line);

    auto child = vn::make_shared<Group>();
    auto leaf  = vn::make_shared<Node>();
    child->addChild(leaf);
    root->addChild(child);

    const RenderState folded = collectRenderState(leaf.get());
    ASSERT_TRUE(folded.cullMode.has_value());
    ASSERT_TRUE(folded.polygonMode.has_value());
    EXPECT_EQ(*folded.cullMode, CullMode::Back);
    EXPECT_EQ(*folded.polygonMode, PolygonMode::Line);
    EXPECT_FALSE(folded.depth.has_value());

    const ResolvedRenderState effective = effectiveRenderState(leaf.get());
    EXPECT_EQ(effective.cullMode, CullMode::Back);
    EXPECT_EQ(effective.polygonMode, PolygonMode::Line);
    EXPECT_TRUE(effective.depth.test);
}

/**
 * @brief A polygon offset folds like every other item, and an inner node replaces rather than adds to it.
 *
 * The offset is what stops two coplanar faces fighting for the depth buffer (a decal on a panel, a highlight
 * over the face it marks, a wireframe over its own fill). It is a CONTENT item: nothing a pass chooses can
 * make those two faces agree, and the value must NOT be additive when nested - a subtree that states its own
 * offset means that offset, not a sum nobody could predict.
 */
TEST(StateNodeTest, PolygonOffsetFoldsAndReplaces)
{
    auto root = vn::make_shared<StateNode>();
    root->setPolygonOffset(PolygonOffset{ 1.0F, 2.0F });

    auto inner = vn::make_shared<StateNode>();
    root->addChild(inner);

    // An inner node that says nothing inherits the offset.
    EXPECT_EQ(collectRenderState(inner.get()).polygonOffset.value_or(PolygonOffset{}), (PolygonOffset{ 1.0F, 2.0F }));

    // One that states its own REPLACES it, item and all.
    inner->setPolygonOffset(PolygonOffset{ 0.5F, 0.25F });
    const ResolvedRenderState effective = effectiveRenderState(inner.get());
    EXPECT_FLOAT_EQ(effective.polygonOffset.factor, 0.5F);
    EXPECT_FLOAT_EQ(effective.polygonOffset.units, 0.25F);

    // Clearing goes back to inheriting.
    inner->clearPolygonOffset();
    EXPECT_FLOAT_EQ(effectiveRenderState(inner.get()).polygonOffset.factor, 1.0F);

    // {0, 0} is the same picture as no offset at all, so the default says so itself.
    EXPECT_TRUE(PolygonOffset{}.isZero());
    EXPECT_FALSE((PolygonOffset{ 0.0F, 1e-4F }.isZero()));
}

TEST(StateNodeTest, FoldDeeperNodeOverridesShallower)
{
    auto outer = vn::make_shared<StateNode>();
    outer->setCullMode(CullMode::Back);

    auto inner = vn::make_shared<StateNode>();
    inner->setCullMode(CullMode::Front);
    inner->setBlend(BlendState());
    outer->addChild(inner);

    const ResolvedRenderState effective = effectiveRenderState(inner.get());
    EXPECT_EQ(effective.cullMode, CullMode::Front);
    EXPECT_FALSE(effective.blend.enabled);
}

TEST(StateNodeTest, FoldCombinesDifferentItemsAcrossLevels)
{
    auto       outer = vn::make_shared<StateNode>();
    DepthState no_write;
    no_write.write = false;
    outer->setDepth(no_write);

    auto inner = vn::make_shared<StateNode>();
    inner->setPolygonMode(PolygonMode::Line);
    outer->addChild(inner);

    auto leaf = vn::make_shared<Node>();
    inner->addChild(leaf);

    const ResolvedRenderState effective = effectiveRenderState(leaf.get());
    EXPECT_TRUE(effective.depth.test);
    EXPECT_FALSE(effective.depth.write);
    EXPECT_EQ(effective.polygonMode, PolygonMode::Line);
    EXPECT_EQ(effective.cullMode, CullMode::None);
}

TEST(StateNodeTest, FoldEmptyWhenPathHasNoStateNode)
{
    auto root = vn::make_shared<Group>();
    auto leaf = vn::make_shared<Node>();
    root->addChild(leaf);

    EXPECT_TRUE(collectRenderState(leaf.get()).empty());
    const ResolvedRenderState effective = effectiveRenderState(leaf.get());
    EXPECT_TRUE(effective.depth.test);
    EXPECT_EQ(effective.cullMode, CullMode::None);
    EXPECT_EQ(effective.polygonMode, PolygonMode::Fill);
}

TEST(StateNodeTest, ProgramSlotSetClear)
{
    StateNode state;
    EXPECT_EQ(state.program(), nullptr);

    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"subtree");
    state.setProgram(program);
    EXPECT_EQ(state.program(), program.get());

    state.clearProgram();
    EXPECT_EQ(state.program(), nullptr);
}

TEST(StateNodeTest, EffectiveProgramLeafWinsOverAncestor)
{
    auto ancestor         = vn::make_shared<StateNode>();
    auto ancestor_program = vn::make_shared<ShaderProgram>();
    ancestor_program->setName(u8"ancestor");
    ancestor->setProgram(ancestor_program);

    // No leaf program -> nearest ancestor StateNode program applies.
    auto holder = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri");
    ancestor->addChild(holder);
    Geometry* geom = dynamic_cast<Geometry*>(holder->children().front().get());
    ASSERT_NE(geom, nullptr);
    EXPECT_EQ(effectiveProgram(geom).get(), ancestor_program.get());

    // A leaf program overrides the ancestor.
    auto leaf_program = vn::make_shared<ShaderProgram>();
    leaf_program->setName(u8"leaf");
    geom->setProgram(leaf_program);
    EXPECT_EQ(effectiveProgram(geom).get(), leaf_program.get());

    // Clearing the leaf falls back to the ancestor program.
    geom->setProgram(nullptr);
    EXPECT_EQ(effectiveProgram(geom).get(), ancestor_program.get());
}

TEST(StateNodeTest, EffectiveProgramDefaultsNull)
{
    auto root   = vn::make_shared<Group>();
    auto holder = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri");
    root->addChild(holder);
    Geometry* geom = dynamic_cast<Geometry*>(holder->children().front().get());
    ASSERT_NE(geom, nullptr);
    EXPECT_EQ(effectiveProgram(geom), nullptr);
}

TEST(SceneTest, CollectCommandsCarriesEffectiveProgram)
{
    Scene scene;
    auto  state   = vn::make_shared<StateNode>();
    auto  program = vn::make_shared<ShaderProgram>();
    program->setName(u8"scene-program");
    state->setProgram(program);

    auto holder = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"geo");
    state->addChild(holder);
    scene.setRoot(state);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].program.get(), program.get());

    // Without any program the command carries the engine default (null).
    Scene plain;
    plain.setRoot(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto plain_commands = (*plain.collectDrawItems(&cam));
    ASSERT_EQ(plain_commands.size(), 1u);
    EXPECT_EQ(plain_commands[0].program, nullptr);
}

TEST(SceneTest, TheDrawResolvesPrimitiveThenGeometryThenStateNode)
{
    Scene scene;
    auto  state          = vn::make_shared<StateNode>();
    auto  state_material = vn::make_shared<Material>();
    auto  state_program  = vn::make_shared<ShaderProgram>();
    state->setMaterial(state_material);
    state->setProgram(state_program);

    auto holder = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"geo");
    state->addChild(holder);
    scene.setRoot(state);

    auto* geom = dynamic_cast<Geometry*>(holder->children().front().get());
    ASSERT_NE(geom, nullptr);
    ASSERT_EQ(geom->primitiveCount(), 1u);

    auto geom_material = vn::make_shared<Material>();
    auto geom_program  = vn::make_shared<ShaderProgram>();
    geom->setMaterial(geom_material);
    geom->setProgram(geom_program);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), geom_material.get()) << "the geometry default beats the StateNode";
    EXPECT_EQ(commands[0].program.get(), geom_program.get());
    EXPECT_EQ(effectiveMaterial(geom).asset().get(), geom_material.get());
    EXPECT_EQ(effectiveProgram(geom).get(), geom_program.get());

    // The draw's own choice beats the geometry default.
    auto      draw_material = vn::make_shared<Material>();
    auto      draw_program  = vn::make_shared<ShaderProgram>();
    Primitive draw          = *geom->primitive(0);
    draw.material           = draw_material;
    draw.program            = draw_program;
    geom->setPrimitive(0, std::move(draw));

    commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), draw_material.get());
    EXPECT_EQ(commands[0].program.get(), draw_program.get());

    // Clearing the draw's overrides falls back to the geometry default, not the StateNode.
    draw          = *geom->primitive(0);
    draw.material = nullptr;
    draw.program  = nullptr;
    geom->setPrimitive(0, std::move(draw));
    commands = (*scene.collectDrawItems(&cam));
    EXPECT_EQ(commands[0].material.asset().get(), geom_material.get());
    EXPECT_EQ(commands[0].program.get(), geom_program.get());

    // Clearing the geometry defaults hands the draws back to the StateNode.
    geom->setMaterial(nullptr);
    geom->setProgram(nullptr);
    commands = (*scene.collectDrawItems(&cam));
    EXPECT_EQ(commands[0].material.asset().get(), state_material.get());
    EXPECT_EQ(commands[0].program.get(), state_program.get());
}

TEST(RenderStateTest, ThePriorityTableIsOnePlaceAndAppliesItemByItem)
{
    // THE table: pass override > content (the folded StateNodes) > default, item by item. One function, one
    // place (StateResolution.hpp's resolveRenderState), so the resolved value is the whole answer.
    RenderState content;
    content.cullMode    = CullMode::Back;
    content.blend       = BlendState{ .enabled = true };
    content.polygonMode = PolygonMode::Line;

    PassRenderState pass;
    pass.polygonMode = PolygonMode::Point;

    const ResolvedCommandState resolved = resolveRenderState(content, pass, Topology::Lines);

    // What the content authored is kept.
    EXPECT_EQ(resolved.state.cullMode, CullMode::Back);
    EXPECT_TRUE(resolved.state.blend.enabled);
    EXPECT_EQ(resolved.topology, Topology::Lines);
    // ... except the one item the pass OVERRIDES: rasterisation is a viewing switch, so it wins even over a
    // content-authored Line (otherwise "back to shaded" could never be reached).
    EXPECT_EQ(resolved.state.polygonMode, PolygonMode::Point);

    // Depth is the asymmetric one: the pass states a POLICY for content that authored none...
    const ResolvedCommandState from_pass = resolveRenderState(RenderState{}, PassRenderState{ .depth = DepthPolicy::TestOnly }, Topology::Triangles);
    EXPECT_TRUE(from_pass.state.depth.test);
    EXPECT_FALSE(from_pass.state.depth.write);
    // ... and the CONTENT's word wins where it has one, compare op included (the pass has no opinion about it).
    DepthState authored_depth;
    authored_depth.compare = CompareOp::Always;
    RenderState depth_content;
    depth_content.depth                 = authored_depth;
    const ResolvedCommandState authored = resolveRenderState(depth_content, PassRenderState{ .depth = DepthPolicy::Disabled }, Topology::Triangles);
    EXPECT_TRUE(authored.state.depth.test) << "an authored depth is kept even where the pass says 'no depth'";
    EXPECT_EQ(authored.state.depth.compare, CompareOp::Always);

    // Nobody said anything: the engine's defaults apply, item by item.
    const ResolvedCommandState defaults = resolveRenderState(RenderState{}, PassRenderState{}, Topology::Triangles);
    EXPECT_TRUE(defaults.state.depth.test);
    EXPECT_TRUE(defaults.state.depth.write);
    EXPECT_EQ(defaults.state.depth.compare, CompareOp::Less);
    EXPECT_EQ(defaults.state.cullMode, CullMode::None);
    EXPECT_FALSE(defaults.state.blend.enabled);
    EXPECT_EQ(defaults.state.polygonMode, PolygonMode::Fill);
    EXPECT_EQ(defaults.topology, Topology::Triangles);

    // The pass' viewpoint override: it wins over the data.
    PassRenderState as_points;
    as_points.topology                = Topology::Points;
    const ResolvedCommandState viewed = resolveRenderState(RenderState{}, as_points, Topology::Triangles);
    EXPECT_EQ(viewed.topology, Topology::Points);

    // The content-only spelling answers exactly like the same call with a pass that overrides nothing.
    const ResolvedRenderState  alone           = applyStateDefaults(content);
    const ResolvedCommandState with_empty_pass = resolveRenderState(content, PassRenderState{}, Topology::Triangles);
    // (the content-only spelling has no data layer, so its topology is the documented default - the same one
    // the two-argument call takes)
    EXPECT_EQ(alone, with_empty_pass.state);
}

TEST(SceneTest, CollectCommandsCarriesStateFromAncestorStateNode)
{
    Scene scene;
    auto  root = vn::make_shared<StateNode>();
    root->setCullMode(CullMode::Back);
    DepthState no_write;
    no_write.write = false;
    root->setDepth(no_write);

    auto holder = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"geo");
    root->addChild(holder);
    scene.setRoot(root);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));

    ASSERT_EQ(commands.size(), 1u);
    // The command carries what the CONTENT authored; the pass completes it (and the default pass state changes
    // nothing here, so the resolution below is the whole picture).
    const auto resolved = resolveRenderState(commands[0].authored_state, PassRenderState{}, Topology::Triangles);
    EXPECT_EQ(resolved.state.cullMode, CullMode::Back);
    EXPECT_TRUE(resolved.state.depth.test);
    EXPECT_FALSE(resolved.state.depth.write);
}

TEST(SceneTest, CollectCommandsDeeperStateNodeOverrides)
{
    Scene scene;
    auto  outer = vn::make_shared<StateNode>();
    outer->setPolygonMode(PolygonMode::Line);

    auto inner = vn::make_shared<StateNode>();
    inner->setPolygonMode(PolygonMode::Point);
    outer->addChild(inner);

    auto holder = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"geo");
    inner->addChild(holder);
    scene.setRoot(outer);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));

    ASSERT_EQ(commands.size(), 1u);
    ASSERT_TRUE(commands[0].authored_state.polygonMode.has_value());
    EXPECT_EQ(*commands[0].authored_state.polygonMode, PolygonMode::Point) << "the deeper StateNode authored it";
}

TEST(SceneTest, CollectCommandsDefaultsStateWithoutStateNode)
{
    Scene scene;
    auto  holder = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"geo");
    scene.setRoot(holder);

    Camera cam;
    setupLookAtCamera(cam);
    auto commands = (*scene.collectDrawItems(&cam));

    ASSERT_EQ(commands.size(), 1u);
    // "Nobody said anything" is a fact of its own, and it is NOT the same as "said the default": the command
    // carries empty items, and the defaults appear in the resolution (where a pass could have said something).
    EXPECT_TRUE(commands[0].authored_state.empty());
    const auto resolved = resolveRenderState(commands[0].authored_state, PassRenderState{}, Topology::Triangles);
    EXPECT_TRUE(resolved.state.depth.test);
    EXPECT_TRUE(resolved.state.depth.write);
    EXPECT_EQ(resolved.state.cullMode, CullMode::None);
    EXPECT_EQ(resolved.state.polygonMode, PolygonMode::Fill);
}

TEST(GeometryTest, RawPositionsDriveCountsAndBounds)
{
    Geometry geom;
    EXPECT_FALSE(geom.hasPositions());
    EXPECT_EQ(geom.primitiveCount(), 0u);
    EXPECT_EQ(geom.vertexCount(), 0u);
    EXPECT_TRUE(geom.boundingBox().isEmpty());

    vn::models::Vec3fArray points = {
        vn::math::Vec3f(0.0f, 0.0f, 0.0f),
        vn::math::Vec3f(2.0f, 0.0f, 0.0f),
        vn::math::Vec3f(0.0f, 3.0f, 0.0f),
    };
    geom.setPositions(packAttribute(points));
    EXPECT_TRUE(geom.hasPositions());
    EXPECT_EQ(geom.positionCount(), 3u);
    EXPECT_EQ(geom.vertexCount(), 3u);

    const Aabbd box = geom.boundingBox();
    EXPECT_TRUE(box.isValid());
    EXPECT_NEAR(box.min().x, 0.0, 1e-9);
    EXPECT_NEAR(box.max().x, 2.0, 1e-9);
    EXPECT_NEAR(box.max().y, 3.0, 1e-9);

    vn::models::UInt32Array indices = { 0u, 1u, 2u };
    setPrimitiveIndices(geom, 0U, packIndices(indices));
    ASSERT_EQ(geom.primitiveCount(), 1u);
    EXPECT_TRUE(geom.primitive(0)->isIndexed());
    EXPECT_EQ(geom.primitive(0)->indices.span().size(), 3u);
    EXPECT_EQ(geom.vertexCount(), 3u);
}

TEST(GeometryTest, NormalsChannelAndRevision)
{
    // Shape setters announce themselves: adding, replacing or removing a channel bumps the revision once; a
    // call that states the same channel again is a no-op and announces nothing.
    Geometry geom;
    EXPECT_FALSE(geom.hasNormals());
    EXPECT_EQ(geom.revision(), 0u);

    vn::models::Vec3fArray points = { vn::math::Vec3f(0, 0, 0), vn::math::Vec3f(1, 0, 0), vn::math::Vec3f(0, 1, 0) };
    geom.setPositions(packAttribute(points));
    EXPECT_EQ(geom.revision(), 1u) << "installing positions adds the channel and its default draw";

    const auto normals = packAttribute(vn::models::Vec3fArray{ vn::math::Vec3f(0, 0, 1), vn::math::Vec3f(0, 0, 1), vn::math::Vec3f(0, 0, 1) });
    geom.setNormals(normals);
    EXPECT_TRUE(geom.hasNormals());
    EXPECT_EQ(geom.normalCount(), 3u);
    EXPECT_EQ(geom.revision(), 2u) << "adding a channel is a shape change";

    // Re-stating exactly the same channel does not describe another shape.
    geom.setNormals(normals);
    EXPECT_EQ(geom.revision(), 2u);

    // Removing an existing channel announces the change; removing it again does not.
    geom.removeBuffer(1);
    EXPECT_FALSE(geom.hasNormals());
    EXPECT_EQ(geom.revision(), 3u);
    geom.removeBuffer(1);
    EXPECT_EQ(geom.revision(), 3u);
}

TEST(GeometryTest, RevisionCanBeReportedByHand)
{
    // The shape setters announce themselves, but a host may still report a version of its own (a model mirror).
    // A later shape setter bumps from whatever value the report left, so an edit cannot be swallowed by the report.
    Geometry               geom;
    vn::models::Vec3fArray points = { vn::math::Vec3f(0, 0, 0) };
    geom.setPositions(packAttribute(points));
    EXPECT_EQ(geom.revision(), 1u);

    geom.setRevision(41u);
    EXPECT_EQ(geom.revision(), 41u);
    EXPECT_THROW(geom.setRevision(40u), std::invalid_argument);
    EXPECT_EQ(geom.revision(), 41u) << "a refused report changes nothing";

    setPrimitiveIndices(geom, 0U, packIndices(std::vector<std::uint32_t>{ 0u }));
    ASSERT_EQ(geom.primitiveCount(), 1u);
    EXPECT_TRUE(geom.primitive(0)->isIndexed());
    EXPECT_EQ(geom.revision(), 42u);
}

TEST(GeometryTest, PrimitiveAndInstanceEditsAnnounceTheShapeChange)
{
    Geometry geom;
    const auto positions = packAttribute(vn::models::Vec3fArray{ vn::math::Vec3f(0, 0, 0), vn::math::Vec3f(1, 0, 0), vn::math::Vec3f(0, 1, 0) });
    geom.setPositions(positions);
    ASSERT_EQ(geom.primitiveCount(), 1u);
    ASSERT_EQ(geom.revision(), 1u);

    const Primitive original = *geom.primitive(0);

    // Assigning the same draw changes nothing.
    geom.setPrimitive(0U, original);
    EXPECT_EQ(geom.revision(), 1u);

    // Replacing one part's topology is a shape change.
    Primitive lines = original;
    lines.topology  = Topology::Lines;
    geom.setPrimitive(0U, lines);
    EXPECT_EQ(geom.revision(), 2u);

    // Appending another draw is a shape change; assigning it again is not.
    geom.addPrimitive(original);
    EXPECT_EQ(geom.revision(), 3u);
    geom.setPrimitive(1U, original);
    EXPECT_EQ(geom.revision(), 3u);

    // Clearing the list is a shape change; clearing it again is not.
    geom.clearPrimitives();
    EXPECT_EQ(geom.revision(), 4u);
    geom.clearPrimitives();
    EXPECT_EQ(geom.revision(), 4u);

    // Installing positions on the primitive-less geometry states the default draw again.
    geom.setPositions(positions);
    ASSERT_EQ(geom.primitiveCount(), 1u);
    EXPECT_EQ(geom.revision(), 5u);

    // The instance stream is part of the shape description; re-stating the same slice is a true no-op.
    const auto                   storage = vn::make_shared<vn::Buffer<float>>(std::vector<float>(16U, 0.0F));
    const vn::BufferSlice<float> stream  = vn::BufferSlice<float>::whole(storage);
    geom.setInstanceTransforms(0U, stream);
    EXPECT_EQ(geom.revision(), 6u) << "replacing the instance stream changes the draw's description";
    const std::uint64_t epoch = geom.contentEpoch();
    geom.setInstanceTransforms(0U, stream);
    EXPECT_EQ(geom.revision(), 6u) << "the same slice does not describe another shape";
    EXPECT_EQ(geom.contentEpoch(), epoch) << "re-stating the same slice is not an edit";

    // The count is part of the Primitive value the description carries; re-stating it is a no-op.
    geom.setInstanceCount(0U, 1U);
    EXPECT_EQ(geom.revision(), 7u);
    geom.setInstanceCount(0U, 1U);
    EXPECT_EQ(geom.revision(), 7u);
    geom.clearInstanceCount(0U);
    EXPECT_EQ(geom.revision(), 8u);

    // Clearing the stream that carries the count resets both as one accepted edit.
    geom.clearInstanceTransforms(0U);
    EXPECT_EQ(geom.revision(), 9u);
    geom.clearInstanceTransforms(0U);
    EXPECT_EQ(geom.revision(), 9u);
}

TEST(GeometryTest, MaterialAndProgramAreGeometryDefaultsNotBatchWrites)
{
    Geometry geom;
    auto     default_material = vn::make_shared<Material>();
    auto     default_program  = vn::make_shared<ShaderProgram>();

    // Shading a leaf is not a draw: a geometry with no primitives keeps drawing nothing. These defaults are not
    // part of the shape description either, so they do not move the shape revision.
    EXPECT_EQ(geom.primitiveCount(), 0u);
    geom.setMaterial(default_material);
    geom.setProgram(default_program);
    EXPECT_EQ(geom.material().asset().get(), default_material.get());
    EXPECT_EQ(geom.program(), default_program.get());
    EXPECT_EQ(geom.primitiveCount(), 0u) << "a default is not a primitive";
    EXPECT_EQ(geom.revision(), 0u) << "geometry-level defaults are not shape";

    vn::models::Vec3fArray points = { vn::math::Vec3f(0, 0, 0), vn::math::Vec3f(1, 0, 0), vn::math::Vec3f(0, 1, 0) };
    geom.setPositions(packAttribute(points));
    ASSERT_EQ(geom.primitiveCount(), 1u);
    EXPECT_EQ(geom.revision(), 1u);
    EXPECT_TRUE(geom.primitive(0)->material.empty()) << "the installed draw states no override yet";
    EXPECT_EQ(geom.primitive(0)->program, nullptr);

    // A primitive's own choice wins, and a later geometry-default write leaves it alone. The primitive itself is
    // part of the shape description, so changing it through setPrimitive moves the revision.
    auto      own_material = vn::make_shared<Material>();
    auto      own_program  = vn::make_shared<ShaderProgram>();
    Primitive draw         = *geom.primitive(0);
    draw.material          = own_material;
    draw.program           = own_program;
    geom.setPrimitive(0, std::move(draw));
    EXPECT_EQ(geom.revision(), 2u);

    geom.setMaterial(default_material);
    geom.setProgram(default_program);
    EXPECT_EQ(geom.revision(), 2u);
    EXPECT_EQ(geom.primitive(0)->material.asset().get(), own_material.get()) << "setMaterial is not a batch write";
    EXPECT_EQ(geom.primitive(0)->program.get(), own_program.get());

    // The same pointer is not an announcement; a real change is, and still only in the content epoch.
    const std::uint64_t epoch = geom.contentEpoch();
    geom.setMaterial(default_material);
    geom.setProgram(default_program);
    EXPECT_EQ(geom.contentEpoch(), epoch);
    geom.setMaterial(nullptr);
    EXPECT_GT(geom.contentEpoch(), epoch);
    EXPECT_EQ(geom.revision(), 2u);
    geom.setProgram(nullptr);
    EXPECT_EQ(geom.revision(), 2u);
    EXPECT_TRUE(geom.material().empty());
    EXPECT_EQ(geom.program(), nullptr);
}

TEST(GeometryTest, ConverterFillsBuffersFromTriangleMesh)
{
    auto mesh = makeUnitTriangle();
    auto geom = geometryFromShape(*mesh);

    ASSERT_NE(geom.get(), nullptr);
    EXPECT_TRUE(geom->hasPositions());
    EXPECT_EQ(geom->positionCount(), 3u);
    EXPECT_EQ(geom->vertexCount(), 3u);
    // The triangle mesh carries no normals, so the converter leaves them empty
    // (the renderer derives normals from the positions when needed).
    EXPECT_FALSE(geom->hasNormals());
    ASSERT_EQ(geom->primitiveCount(), 1u);
    EXPECT_FALSE(geom->primitive(0)->isIndexed());

    // The converter is the Shape -> vertex-data bridge; a geometry filled by
    // the per-channel setters must carry exactly the same data.
    Geometry via_setters;
    via_setters.setPositions(packAttribute(mesh->positions()));
    EXPECT_TRUE(via_setters.hasPositions());
    EXPECT_EQ(via_setters.vertexCount(), 3u);
    EXPECT_EQ(via_setters.positionCount(), geom->positionCount());
    EXPECT_EQ(via_setters.primitiveCount(), 1u) << "a channel setter installs the default draw";
    EXPECT_EQ(via_setters.hasNormals(), geom->hasNormals());
}

TEST(GeometryTest, ConverterTriangulatesQuadAndMixedMeshes)
{
    auto quad = vn::make_shared<vn::models::QuadMesh>();
    quad->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0) });
    const auto quad_geometry = geometryFromShape(*quad);
    ASSERT_NE(quad_geometry.get(), nullptr);
    ASSERT_EQ(quad_geometry->primitiveCount(), 1u);
    EXPECT_EQ(quad_geometry->primitive(0)->indices.span().size(), 6u);
    EXPECT_EQ(quad_geometry->primitive(0)->indices.span()[0], 0u);
    EXPECT_EQ(quad_geometry->primitive(0)->indices.span()[5], 3u);
    const auto quad_triangles = vn::obj_cast<vn::models::QuadMesh>(*quad).toTriangleMesh();
    EXPECT_EQ(quad_triangles->triangleCount(), 2u);

    auto mixed = vn::make_shared<vn::models::MixedMesh>();
    mixed->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0), Vec3f(-1, 0, 0) });
    mixed->setFaceOffsets({ 0u, 5u });
    const auto mixed_geometry = geometryFromShape(*mixed);
    ASSERT_NE(mixed_geometry.get(), nullptr);
    ASSERT_EQ(mixed_geometry->primitiveCount(), 1u);
    EXPECT_EQ(mixed_geometry->primitive(0)->indices.span().size(), 9u);

    mixed->setFaceOffsets({ 0u, 3u });
    EXPECT_EQ(geometryFromShape(*mixed).get(), nullptr) << "invalid mesh topology is rejected before conversion";
}

TEST(GeometryTest, ConverterTessellatesAnAnalyticBox)
{
    // An analytic solid owns no vertices: geometryFromShape() tessellates it at this boundary, so the renderer sees
    // the same six flat faces (24 corners carrying per-face normals, an indexed triangle draw) a hand-built box
    // would state.
    const auto box  = vn::make_shared<vn::models::Box>(2.0f, 4.0f, 6.0f);
    const auto geom = geometryFromShape(*box);

    ASSERT_NE(geom.get(), nullptr);
    EXPECT_EQ(geom->positionCount(), 24u);
    EXPECT_EQ(geom->normalCount(), 24u);
    EXPECT_EQ(geom->vertexCount(), 24u);
    ASSERT_EQ(geom->primitiveCount(), 1u);
    EXPECT_TRUE(geom->primitive(0)->isIndexed());
    EXPECT_EQ(geom->primitive(0)->indices.span().size(), 36u);
}

TEST(GeometryTest, ConverterSharesTheMeshVertexStorage)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    mesh->setNormals({ vn::math::Vec3f(0.0f, 0.0f, 1.0f), vn::math::Vec3f(0.0f, 0.0f, 1.0f), vn::math::Vec3f(0.0f, 0.0f, 1.0f) });
    mesh->setTexcoords({ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 0.0f), vn::math::Vec2f(0.0f, 1.0f) });

    const auto geom = geometryFromShape(*mesh);
    ASSERT_NE(geom.get(), nullptr);

    const AttributeChannel* positions = geom->buffer(0);
    const AttributeChannel* normals   = geom->buffer(1);
    const AttributeChannel* uvs       = geom->buffer(Geometry::kTexCoordLocation);
    ASSERT_NE(positions, nullptr);
    ASSERT_NE(normals, nullptr);
    ASSERT_NE(uvs, nullptr);

    // ONE allocation per attribute: the geometry reads the mesh's own scalars instead of a repacked copy.
    EXPECT_EQ(positions->scalars().data(), mesh->positionsBuffer()->data());
    EXPECT_EQ(normals->scalars().data(), mesh->normalsBuffer()->data());
    EXPECT_EQ(uvs->scalars().data(), mesh->texcoordsBuffer()->data());
    EXPECT_EQ(positions->components, 3u);
    EXPECT_EQ(uvs->components, 2u);

    // ...and reading through the geometry yields the mesh's own coordinates.
    const std::array<float, 3> second = positions->xyz(1);
    EXPECT_FLOAT_EQ(second[0], 1.0f);
    EXPECT_FLOAT_EQ(second[1], 0.0f);
    EXPECT_FLOAT_EQ(second[2], 0.0f);

    // The typed mesh view and the scalar run the geometry reads are the same bytes.
    EXPECT_EQ(mesh->positions().data(), reinterpret_cast<const vn::math::Vec3f*>(positions->scalars().data()));
    EXPECT_EQ(mesh->positions()[1].x, second[0]);

    EXPECT_EQ(geom->positionCount(), 3u);
    EXPECT_EQ(geom->normalCount(), 3u);
    EXPECT_EQ(geom->texcoordCount(), 3u);
}

TEST(GeometryTest, ConverterSharesTheMeshIndexStorage)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    mesh->setIndices({ 0u, 1u, 2u });

    const auto geom = geometryFromShape(*mesh);
    ASSERT_NE(geom.get(), nullptr);
    ASSERT_EQ(geom->primitiveCount(), 1u);
    ASSERT_TRUE(geom->primitive(0)->isIndexed());

    // The index stream is shared too: one allocation, read by both sides.
    EXPECT_EQ(geom->primitive(0)->indices.span().data(), mesh->indicesBuffer()->data());
    EXPECT_EQ(geom->primitive(0)->indices.span().size(), 3u);
    EXPECT_EQ(geom->primitive(0)->indices.span()[2], 2u);

    // ...and because the geometry holds the buffer rather than a snapshot, the stream it reads is the one the mesh
    // installed. Replacing the index array is a GEOMETRY-level change: the mesh points at a new buffer, and the
    // geometry keeps reading the one it was given until it is rebuilt or its revision is bumped.
    mesh->setIndices({ 0u, 2u, 1u, 0u, 1u, 2u });
    EXPECT_NE(geom->primitive(0)->indices.span().data(), mesh->indicesBuffer()->data());
    EXPECT_EQ(geom->primitive(0)->indices.span().size(), 3u) << "the geometry still reads the buffer it was given";
}

TEST(GeometryTest, AHandBuiltDrawPreparesItsOwnTree)
{
    // Hand-authored data (setPositions + an index span, no mesh anywhere) is the same kind of triangle stream as a
    // mesh's, so it gets the same calls and the same answers: the drawing frame owns the tree of the stream it draws.
    const auto geometry = makeGridGeometry(2u); // 8 triangles
    ASSERT_EQ(geometry->primitiveCount(), 1u);
    EXPECT_EQ(geometry->bvh(0), nullptr) << "a geometry builds no tree by itself";

    // A leaf of two: this case is about PRUNING, and a tree that held all eight triangles in one leaf could not prune
    // anything (the engine's own default leaf is coarse - see ThePreparedTreeIsSealedAndKeepsTheEnginesCoarseLeaf).
    ASSERT_TRUE(geometry->prepareBvh(0, vn::geom::spatial::BvhBuilder{}.leafSize(2u)));
    const Geometry::Bvh* tree = geometry->bvh(0);
    ASSERT_NE(tree, nullptr);
    EXPECT_EQ(tree->primCount(), 8u) << "one primitive per triangle, so a primitive id is the triangle ordinal";
    EXPECT_TRUE(tree->validate()) << "the tree satisfies its own containment and ordering invariants";

    const std::uint64_t         before = geometry->triangleTestCount();
    const RayIntersectionResult hit =
        RayIntersection::intersect(vn::geom::spatial::Rayd(Point3d(1.25, 0.1, 1.0), Vec3d(0.0, 0.0, -1.0)), geometry, Mat4d());
    ASSERT_TRUE(hit.hit);
    EXPECT_EQ(hit.triangleIndex, 2u) << "cell (1, 0)'s first triangle is ordinal 2 in row order";
    EXPECT_LT(geometry->triangleTestCount() - before, 8u) << "the pick ran through the tree, not over every triangle";

    ASSERT_TRUE(geometry->prepareBvh(0));
    EXPECT_EQ(geometry->bvh(0), tree) << "preparing twice on unchanged bytes builds nothing";
}

TEST(GeometryTest, MovingTheStreamDropsThePreparedTree)
{
    auto positions = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f });
    auto geometry  = vn::make_shared<Geometry>();
    geometry->setPositions(positions);
    ASSERT_TRUE(geometry->prepareBvh(0));
    ASSERT_NE(geometry->bvh(0), nullptr);

    // The same buffer, new bytes, announced the way a writer announces them: the cached tree describes the old
    // triangles, so the key no longer matches and the draw answers "no tree" instead of a stale one.
    {
        auto edit = positions->edit();
        edit[0]   = 5.0f;
    }
    EXPECT_EQ(geometry->bvh(0), nullptr) << "钥匙不符 = 没有树，不会给出错答案";

    ASSERT_TRUE(geometry->prepareBvh(0)) << "an announced edit is rebuilt on the next preparation";
    EXPECT_NE(geometry->bvh(0), nullptr);

    // A line draw never holds a tree at all: it has no triangle stream to index.
    Primitive lines;
    lines.topology = Topology::Lines;
    geometry->addPrimitive(lines);
    EXPECT_FALSE(geometry->prepareBvh(1));
    EXPECT_EQ(geometry->bvh(1), nullptr);

    geometry->clearBvh();
    EXPECT_EQ(geometry->bvh(0), nullptr) << "dropping forgets every prepared tree";
}

TEST(GeometryTest, TwoDrawsOverOneIndexStreamShareOneTree)
{
    // One index run drawn twice (two materials over one surface) is ONE triangle stream: the second draw adopts the
    // first draw's handle instead of building an identical tree over the same triangles.
    const auto geometry = makeGridGeometry(2u);
    geometry->addPrimitive(*geometry->primitive(0));

    ASSERT_TRUE(geometry->prepareBvh(0));
    const Geometry::Bvh* first = geometry->bvh(0);
    ASSERT_NE(first, nullptr);
    ASSERT_TRUE(geometry->prepareBvh(1));
    EXPECT_EQ(geometry->bvh(1), first) << "the same key is the same stream: one immutable tree, two holders";
}

TEST(GeometryTest, MeshSourceGeometryAdoptsTheMeshesTree)
{
    auto mesh = makeUnitTriangle();
    ASSERT_TRUE(mesh->buildBvh());
    const std::shared_ptr<const vn::models::Mesh::Bvh> mesh_tree = mesh->sharedBvh();
    ASSERT_NE(mesh_tree, nullptr);

    const auto geometry = geometryFromShape(*mesh);
    ASSERT_NE(geometry.get(), nullptr);
    EXPECT_EQ(geometry->bvh(0), mesh_tree.get()) << "the draw IS the mesh's stream: the geometry holds that tree";
    ASSERT_TRUE(geometry->prepareBvh(0));
    EXPECT_EQ(geometry->bvh(0), mesh_tree.get()) << "preparing adopts the same tree, it does not build a second one";
}

TEST(GeometryTest, ThePreparedTreeIsSealedAndKeepsTheEnginesCoarseLeaf)
{
    // Two facts a big model pays for, pinned on eight triangles: the tree holds no per-primitive volume (it is a
    // cache of the draw's bytes and is never updated), and the engine's default leaf is coarse enough that eight
    // primitives stay in ONE node instead of being split four ways.
    const auto geometry = makeGridGeometry(2u);
    ASSERT_TRUE(geometry->prepareBvh(0));

    const Geometry::Bvh* tree = geometry->bvh(0);
    ASSERT_NE(tree, nullptr);
    EXPECT_TRUE(tree->isSealed()) << "a draw's tree is published read-only, so the build's volumes are scratch";
    EXPECT_EQ(tree->primCount(), 8u) << "sealing drops the volumes, never the primitive count";
    EXPECT_TRUE(tree->validate()) << "a sealed tree still satisfies every invariant a mutable one does";
    EXPECT_EQ(tree->qualityReport().leaf_count, 1u)
        << "kPickTreeLeafSize (64) is what makes a tree over N triangles cost N/64 nodes rather than N/4";
}

TEST(GeometryTest, TheCallerChoosesTheLeafSizeOfItsPickTree)
{
    const auto geometry = makeGridGeometry(2u);
    ASSERT_TRUE(geometry->prepareBvh(0, vn::geom::spatial::BvhBuilder{}.leafSize(2u)));

    const Geometry::Bvh* tree = geometry->bvh(0);
    ASSERT_NE(tree, nullptr);
    EXPECT_GT(tree->qualityReport().leaf_count, 1u) << "a finer leaf splits the same eight triangles";
    EXPECT_TRUE(tree->isSealed()) << "the granularity is the caller's; the read-only shape of the result is not";
}

TEST(GeometryTest, ATriangulatedQuadMeshAdoptsNothing)
{
    // A QuadMesh's geometry reads a NEW triangle buffer produced by the converter. The values equal the source's
    // triangles, but the stream is not the same stream, and a tree keyed by identity must not be borrowed across
    // that boundary: the geometry prepares its own tree when someone asks for one.
    auto quad = vn::make_shared<vn::models::QuadMesh>();
    quad->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0) });
    ASSERT_TRUE(quad->buildBvh());

    const auto geometry = geometryFromShape(*quad);
    ASSERT_NE(geometry.get(), nullptr);
    EXPECT_EQ(geometry->bvh(0), nullptr) << "only geometryFromMesh() adopts; a triangulating converter does not";
    EXPECT_TRUE(geometry->prepareBvh(0)) << "the new stream gets its own tree on demand";
    EXPECT_NE(geometry->bvh(0), nullptr);
}

TEST(GeometryTest, TexcoordChannelUsesTheCanonicalLocation)
{
    // The number is part of the contract only in the sense that it must stay
    // stable and must not collide with the custom-channel range the backend
    // forwards; the backend binds the array under vn_TexCoord0 by name.
    EXPECT_EQ(Geometry::kTexCoordLocation, 8u);

    Geometry geom;
    EXPECT_FALSE(geom.hasTexcoords());
    EXPECT_EQ(geom.texcoordCount(), 0u);
    const std::uint64_t before = geom.revision();

    geom.setTexcoords2(packAttribute(vn::models::Vec2fArray{ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 0.0f), vn::math::Vec2f(0.0f, 1.0f) }));

    EXPECT_TRUE(geom.hasTexcoords());
    EXPECT_EQ(geom.texcoordCount(), 3u);
    EXPECT_EQ(geom.revision(), before + 1u) << "a channel write is a shape change and announces itself";

    const AttributeChannel* channel = geom.buffer(Geometry::kTexCoordLocation);
    ASSERT_NE(channel, nullptr);
    EXPECT_EQ(channel->components, 2u) << "a UV is two scalars per vertex, not three";
    EXPECT_EQ(channel->vertexCount(), 3u);
}

TEST(GeometryTest, ConverterCopiesTexcoordsWhenTheyMatchTheVertexCount)
{
    auto mesh = makeUnitTriangle();
    mesh->setTexcoords({ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 0.0f), vn::math::Vec2f(0.0f, 1.0f) });

    const auto geom = geometryFromShape(*mesh);
    ASSERT_NE(geom.get(), nullptr);
    EXPECT_TRUE(geom->hasTexcoords());
    EXPECT_EQ(geom->texcoordCount(), 3u);
}

TEST(GeometryTest, ConverterSkipsTexcoordsThatDoNotMatchTheVertexCount)
{
    auto mesh = makeUnitTriangle();
    // Two UVs for three vertices: a channel that cannot be indexed per vertex
    // is dropped rather than sampled against the wrong UV.
    mesh->setTexcoords({ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 1.0f) });

    const auto geom = geometryFromShape(*mesh);
    ASSERT_NE(geom.get(), nullptr);
    EXPECT_FALSE(geom->hasTexcoords());
}

TEST(GeometryTest, ConverterForwardsVertexColorsWhenTheyMatchTheVertexCount)
{
    // No colours authored: no colour channel at all (not a white one) - the shading then fetches nothing.
    EXPECT_FALSE(geometryFromShape(*makeUnitTriangle())->hasColors());

    auto mesh = makeUnitTriangle();
    mesh->setColors({ vn::math::Vec4f(1.0f, 0.0f, 0.0f, 1.0f), vn::math::Vec4f(0.0f, 1.0f, 0.0f, 1.0f), vn::math::Vec4f(0.0f, 0.0f, 1.0f, 1.0f) });

    const auto geom = geometryFromShape(*mesh);
    ASSERT_NE(geom.get(), nullptr);
    EXPECT_TRUE(geom->hasColors());
    EXPECT_EQ(geom->colorCount(), 3u);

    const AttributeChannel* colors = geom->buffer(Geometry::kColorLocation);
    ASSERT_NE(colors, nullptr);
    EXPECT_EQ(Geometry::kColorLocation, 2u) << "the colour attribute is the shader ABI's location 2";
    EXPECT_EQ(colors->components, 4u) << "the engine's stages declare the colour as a vec4";
    EXPECT_EQ(colors->scalars().data(), mesh->colorsBuffer()->data()) << "one allocation, not a repack";

    // A colour array that cannot be indexed per vertex is dropped, exactly like a mismatched texcoord array.
    auto mismatched = makeUnitTriangle();
    mismatched->setColors({ vn::math::Vec4f(1.0f, 0.0f, 0.0f, 1.0f) });
    EXPECT_FALSE(geometryFromShape(*mismatched)->hasColors());
}

TEST(GeometryTest, OpenAttributeChannelList)
{
    Geometry geom;
    EXPECT_EQ(geom.bufferCount(), 0u);
    EXPECT_TRUE(geom.bufferLocations().empty());
    const std::uint64_t base = geom.revision();

    // Any number of custom channels can be added at arbitrary locations.
    const AttributeChannel colour = AttributeChannel::packed({ 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f }, 4u);
    geom.addBuffer(2, colour);
    const AttributeChannel size = AttributeChannel::packed({ 1.0f, 2.0f, 3.0f }, 1u);
    geom.addBuffer(4, size);

    EXPECT_EQ(geom.bufferCount(), 2u);
    ASSERT_NE(geom.buffer(2), nullptr);
    EXPECT_EQ(geom.buffer(2)->components, 4u);
    EXPECT_FALSE(geom.buffer(2)->empty());
    EXPECT_EQ(geom.buffer(2)->floatCount(), 8u);
    ASSERT_NE(geom.buffer(4), nullptr);
    EXPECT_EQ(geom.buffer(4)->components, 1u);
    EXPECT_EQ(geom.buffer(4)->floatCount(), 3u);
    EXPECT_EQ(geom.bufferLocations(), (std::vector<std::uint32_t>{ 2, 4 }));
    EXPECT_EQ(geom.revision(), base + 2u) << "each added channel is one shape change";

    // Re-stating a location with the same channel changes nothing.
    AttributeChannel replaced = colour;
    geom.addBuffer(2, replaced);
    EXPECT_EQ(geom.bufferCount(), 2u);
    EXPECT_EQ(geom.revision(), base + 2u);

    geom.removeBuffer(4);
    EXPECT_FALSE(geom.hasBuffer(4));
    EXPECT_EQ(geom.bufferLocations(), (std::vector<std::uint32_t>{ 2 }));
    EXPECT_EQ(geom.revision(), base + 3u);

    // A stride above four scalars has no vertex format: the host boundary refuses it instead of handing the backend
    // an undefined format.
    const AttributeChannel too_wide = AttributeChannel::packed({ 1.0f, 2.0f, 3.0f, 4.0f, 5.0f }, AttributeChannel::kMaxComponents + 1u);
    EXPECT_THROW(geom.addBuffer(5, too_wide), std::invalid_argument);
    EXPECT_FALSE(geom.hasBuffer(5));
    EXPECT_EQ(geom.revision(), base + 3u);
}

// ============ Attribute stride (components) ============

namespace
{

/**
 * @brief Builds a vec4 position channel (xyz + w) for a triangle.
 *
 * @param points Triangle vertices; each is padded to four components with w=1.
 * @return Position buffer with components = 4.
 */
AttributeChannel makeVec4Positions(const std::vector<vn::math::Vec3f>& points)
{
    std::vector<float> scalars;
    scalars.reserve(points.size() * 4u);
    for (const auto& p : points) {
        scalars.push_back(p.x);
        scalars.push_back(p.y);
        scalars.push_back(p.z);
        scalars.push_back(1.0f);
    }
    return AttributeChannel::packed(std::move(scalars), 4u);
}

} // namespace

TEST(GeometryTest, AttributeChannelStrideAccessors)
{
    AttributeChannel buffer;
    EXPECT_EQ(buffer.stride(), 0u);
    EXPECT_EQ(buffer.vertexCount(), 0u); // no data, no layout

    buffer.components = 4;
    EXPECT_EQ(buffer.vertexCount(), 0u); // layout but still no data

    // Two complete vec4 vertices plus a trailing partial vertex: the partial
    // one is not a vertex.
    buffer = AttributeChannel::packed({ 1.0f, 2.0f, 3.0f, 1.0f, 4.0f, 5.0f, 6.0f, 1.0f, 7.0f, 8.0f, 9.0f }, 4u);
    EXPECT_EQ(buffer.stride(), 4u);
    EXPECT_EQ(buffer.vertexCount(), 2u);

    const std::array<float, 3> first = buffer.xyz(0);
    EXPECT_FLOAT_EQ(first[0], 1.0f);
    EXPECT_FLOAT_EQ(first[1], 2.0f);
    EXPECT_FLOAT_EQ(first[2], 3.0f);
    const std::array<float, 3> second = buffer.xyz(1);
    EXPECT_FLOAT_EQ(second[0], 4.0f);
    EXPECT_FLOAT_EQ(second[1], 5.0f);
    EXPECT_FLOAT_EQ(second[2], 6.0f);

    // A zero stride carries no usable layout.
    buffer.components = 0;
    EXPECT_EQ(buffer.vertexCount(), 0u);
}

TEST(AttributeChannelTest, SharedChannelReadsTheBuffersOwnScalars)
{
    // The sharing design rests on this: a Vec3f is three tightly packed floats and a Vec2f is two, so a run
    // of scalars IS a run of vertices (this is also static_asserted in Mesh.cpp).
    static_assert(sizeof(vn::math::Vec3f) == 3u * sizeof(float));
    static_assert(sizeof(vn::math::Vec2f) == 2u * sizeof(float));

    auto buffer = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f });

    const AttributeChannel channel = AttributeChannel::shared(buffer, 3u);
    EXPECT_EQ(channel.components, 3u);
    EXPECT_EQ(channel.floatCount(), 6u);
    EXPECT_EQ(channel.vertexCount(), 2u);
    // The channel adds no storage of its own: it reads the buffer's scalars in place.
    EXPECT_EQ(channel.scalars().data(), buffer->data());

    const std::array<float, 3> second = channel.xyz(1);
    EXPECT_FLOAT_EQ(second[0], 4.0f);
    EXPECT_FLOAT_EQ(second[1], 5.0f);
    EXPECT_FLOAT_EQ(second[2], 6.0f);

    // The buffer is re-read, not snapshotted, so GROWING it is followed: the new length shows up and the view
    // is re-derived from the handle. A cached pointer + count would be stale here (and could point at freed
    // memory), which is exactly what holding the buffer instead of a snapshot avoids.
    {
        auto edit = buffer->edit();
        edit.append(std::vector<float>{ 7.0f, 8.0f, 9.0f });
    }
    EXPECT_EQ(channel.floatCount(), 9u);
    EXPECT_EQ(channel.vertexCount(), 3u);
    EXPECT_EQ(channel.scalars().data(), buffer->data());
    EXPECT_FLOAT_EQ(channel.scalars()[8], 9.0f);

    // The channel has to keep the buffer alive — the scalars live inside it. (Reading them after dropping
    // the local handle would be a use-after-free, not a wrong value, if this reference were missing.)
    ASSERT_EQ(buffer.useCount(), 2u);
    buffer = nullptr;
    EXPECT_FLOAT_EQ(channel.scalars()[3], 4.0f);
}

TEST(GeometryTest, Vec4PositionsUseComponentsAsStride)
{
    Geometry geom;
    // A triangle offset away from the origin, stored as vec4. A stride-blind
    // reader would treat the w = 1 values as vertex data: it would read 4
    // "vertices" out of 12 floats and fold w = 1 into the bounds.
    geom.addBuffer(0, makeVec4Positions({ vn::math::Vec3f(1.0f, 2.0f, 0.5f), vn::math::Vec3f(3.0f, 2.0f, 0.5f), vn::math::Vec3f(1.0f, 5.0f, 0.5f) }));

    EXPECT_EQ(geom.positionCount(), 3u);
    EXPECT_EQ(geom.vertexCount(), 3u);

    const Aabbd box = geom.boundingBox();
    ASSERT_TRUE(box.isValid());
    EXPECT_NEAR(box.min().x, 1.0, 1e-9);
    EXPECT_NEAR(box.max().x, 3.0, 1e-9);
    EXPECT_NEAR(box.min().y, 2.0, 1e-9);
    EXPECT_NEAR(box.max().y, 5.0, 1e-9);
    EXPECT_NEAR(box.min().z, 0.5, 1e-9);
    EXPECT_NEAR(box.max().z, 0.5, 1e-9);
}

TEST(GeometryTest, Vec4NormalsCountedByStride)
{
    Geometry geom;
    geom.addBuffer(0, makeVec4Positions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) }));
    geom.addBuffer(1, makeVec4Positions({ vn::math::Vec3f(0.0f, 0.0f, 1.0f), vn::math::Vec3f(0.0f, 0.0f, 1.0f) }));
    EXPECT_EQ(geom.positionCount(), 3u);
    EXPECT_EQ(geom.normalCount(), 2u);
}

TEST(GeometryTest, ZeroStrideBufferBoundsNothing)
{
    Geometry geom;
    // A zero stride carries no usable layout, so the channel is empty and an empty channel is absent.
    const AttributeChannel broken = AttributeChannel::packed({ 1.0f, 2.0f, 3.0f }, 0u);
    EXPECT_TRUE(broken.empty());
    geom.addBuffer(0, broken);

    EXPECT_EQ(geom.buffer(0), nullptr);
    EXPECT_FALSE(geom.hasPositions());
    EXPECT_EQ(geom.positionCount(), 0u);
    EXPECT_EQ(geom.primitiveCount(), 0u) << "no data does not install a default draw";
    // No usable positions -> empty bound, so nothing is culled out by accident
    // and nothing is drawn from a phantom vertex.
    EXPECT_TRUE(geom.boundingBox().isEmpty());
}

TEST(GeometryTest, SubThreeComponentChannelBoundsNothing)
{
    Geometry geom;
    // Two floats per vertex cannot carry xyz.
    const AttributeChannel flat = AttributeChannel::packed({ 1.0f, 2.0f, 3.0f, 4.0f }, 2u);
    geom.addBuffer(0, flat);

    EXPECT_EQ(geom.positionCount(), 2u); // two 2-component vertices
    EXPECT_TRUE(geom.boundingBox().isEmpty());
}

TEST(RayIntersectionTest, PicksVec4PositionGeometry)
{
    // Regression: picking assumed three floats per vertex, so vec4 positions
    // were read as a corrupted triangle soup and the ray missed (or hit the
    // wrong place).
    auto scene = vn::make_shared<Scene>();
    auto root  = vn::make_shared<Group>();
    auto geom  = vn::make_shared<Geometry>();
    geom->setName(u8"vec4-tri");
    geom->addBuffer(0, makeVec4Positions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) }));
    root->addChild(geom);
    scene->setRoot(root);

    vn::geom::spatial::Rayd ray(vn::math::Point3d(0.25, 0.25, 1.0), Vec3d(0, 0, -1));
    RayIntersectionResult   hit = RayIntersection::intersectScene(ray, scene.get());
    EXPECT_TRUE(hit.hit);
    EXPECT_EQ(hit.geometry.get(), geom.get());
    EXPECT_NEAR(hit.distance, 1.0, 1e-6);
    EXPECT_NEAR(hit.point.x, 0.25, 1e-6);
    EXPECT_NEAR(hit.point.y, 0.25, 1e-6);

    // A ray outside the (correctly read) triangle still misses.
    vn::geom::spatial::Rayd off_ray(vn::math::Point3d(5.0, 5.0, 1.0), Vec3d(0, 0, -1));
    EXPECT_FALSE(RayIntersection::intersectScene(off_ray, scene.get()).hit);
}

TEST(SceneTest, CollectCommandsKeepsVec4PositionGeometryInView)
{
    // The culling consequence of the stride fix: a vec4-position triangle
    // inside the frustum must be collected, which requires its bound to be
    // derived with the correct stride.
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  node = vn::make_shared<MatrixTransform>();
    node->setMatrix(vn::math::translate(Vec3d(0.0, 0.0, -3.0)));
    auto geom = vn::make_shared<Geometry>();
    geom->setName(u8"vec4-tri");
    geom->addBuffer(0, makeVec4Positions({ vn::math::Vec3f(-0.5f, -0.5f, 0.0f), vn::math::Vec3f(0.5f, -0.5f, 0.0f), vn::math::Vec3f(0.0f, 0.5f, 0.0f) }));
    node->addChild(geom);
    root->addChild(node);

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].geometry->name(), u8"vec4-tri");

    // The same geometry pushed far outside the view is still culled, so the
    // fix did not disable culling for this data layout.
    node->setMatrix(vn::math::translate(Vec3d(400.0, 0.0, -3.0)));
    EXPECT_TRUE(scene.collectDrawItems(&cam)->empty());
}

// ============ Traversal: world accumulation, bounds, child access ============

TEST(NodeTest, ChildrenRefMirrorsChildrenInOrder)
{
    auto group  = vn::make_shared<Group>();
    auto first  = vn::make_shared<Node>();
    auto second = vn::make_shared<Node>();
    first->setName(u8"first");
    second->setName(u8"second");
    group->addChild(second);
    group->addChild(first);

    const std::vector<sptr<Node>>& borrowed = group->children();
    ASSERT_EQ(borrowed.size(), 2u);
    EXPECT_EQ(borrowed[0].get(), second.get()); // insertion order
    EXPECT_EQ(borrowed[1].get(), first.get());

    group->removeChild(second.get());
    EXPECT_EQ(group->children().size(), 1u);
    EXPECT_EQ(group->children()[0].get(), first.get());

    auto empty = vn::make_shared<Group>();
    EXPECT_TRUE(empty->children().empty());
}

TEST(NodeTest, DeepHierarchyWorldMatrixFoldsWholeChain)
{
    // A 12-level chain of transforms: worldMatrix() must fold every level, in
    // root-to-leaf order, and match the reference product accumulated
    // top-down. The previous recursive form produced the same matrix but
    // recomputed the ancestor chain at each level (O(depth^2)); this pins the
    // semantics of the iterative form.
    auto                                        root   = vn::make_shared<Group>();
    sptr<Group>                        parent = root;
    Mat4d                                       reference; // identity
    std::vector<Mat4d>                          expected_world;
    std::vector<sptr<MatrixTransform>> levels;

    for (int level = 0; level < 12; ++level) {
        auto        transform = vn::make_shared<MatrixTransform>();
        const Mat4d local     = vn::math::translate(Vec3d(0.1, 0.1, -0.2)) * vn::math::rotate(Vec3d(0.0, 1.0, 0.0), 0.3);
        transform->setMatrix(local);
        parent->addChild(transform);
        reference = reference * local;
        expected_world.push_back(reference);
        parent = transform;
        levels.push_back(transform);
    }

    auto leaf = geometryOf(*makeUnitTriangle());
    parent->addChild(leaf);

    const auto close = [](const Mat4d& lhs, const Mat4d& rhs) {
        for (std::size_t row = 0; row < 4u; ++row) {
            for (std::size_t col = 0; col < 4u; ++col) {
                if (std::abs(lhs.element(row, col) - rhs.element(row, col)) > 1e-9) {
                    return false;
                }
            }
        }
        return true;
    };

    for (std::size_t i = 0; i < levels.size(); ++i) {
        EXPECT_TRUE(close(levels[i]->worldMatrix(), expected_world[i])) << "level " << i;
    }
    EXPECT_TRUE(close(leaf->worldMatrix(), expected_world.back()));

    // The collection pass bakes the same accumulated matrix into the command,
    // so the traversal's top-down accumulation matches worldMatrix().
    auto scene = vn::make_shared<Scene>();
    scene->setRoot(root);
    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = (*scene->collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_TRUE(close(commands[0].model_matrix, leaf->worldMatrix()));
}

TEST(SceneTest, CollectCommandsAccumulatesWorldMatrixAcrossNesting)
{
    // Layout: root -> T1(+100 x, out of view) -> Group -> T2(-100 x, -3 z)
    // -> geometry. Each node's world matrix must be the product down the
    // chain: the group's bound is the geometry's world-space bound (not the
    // group's own translation), so the subtree is NOT culled, and the baked
    // matrix returns to the origin.
    Scene scene;
    auto  root  = setIdentityRoot(scene);
    auto  outer = vn::make_shared<MatrixTransform>();
    outer->setMatrix(vn::math::translate(Vec3d(100.0, 0.0, 0.0)));
    auto middle = vn::make_shared<Group>();
    auto inner  = vn::make_shared<MatrixTransform>();
    inner->setMatrix(vn::math::translate(Vec3d(-100.0, 0.0, -3.0)));
    auto geom = geometryOf(*makeUnitTriangle());
    geom->setName(u8"nested");
    root->addChild(outer);
    outer->addChild(middle);
    middle->addChild(inner);
    inner->addChild(geom);

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].geometry->name(), u8"nested");
    EXPECT_NEAR(commands[0].model_matrix.element(0, 3), 0.0, 1e-9);
    EXPECT_NEAR(commands[0].model_matrix.element(2, 3), -3.0, 1e-9);

    // Moving the geometry genuinely out of view still culls it, i.e. the
    // container bound is being derived from the children rather than ignored.
    inner->setMatrix(vn::math::translate(Vec3d(-100.0, 0.0, 500.0)));
    EXPECT_TRUE(scene.collectDrawItems(&cam)->empty());
}

TEST(SceneTest, CollectCommandsCullsContainersByUnionOfChildren)
{
    // Two children of one group: one in view, one far away. The group's bound
    // covers both, so the group is not culled, but only the visible child
    // survives its own leaf test.
    Scene scene;
    auto  root      = setIdentityRoot(scene);
    auto  group     = vn::make_shared<Group>();
    auto  near_node = makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"near");
    auto  far_node  = makeTriangleNode(Vec3d(500.0, 0.0, -3.0), nullptr, u8"far");
    group->addChild(near_node);
    group->addChild(far_node);
    root->addChild(group);

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].geometry->name(), u8"near");
}

TEST(SceneTest, CollectCommandsPreservesCollectionOrderForEqualDepth)
{
    // The distance-sort key must keep std::stable_sort's tie-breaking: equal
    // distances stay in collection order (insertion order here), which user
    // code relies on for deterministic frames.
    Scene scene;
    auto  root   = setIdentityRoot(scene);
    auto  first  = makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"first");
    auto  second = makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"second");
    auto  third  = makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"third");
    root->addChild(first);
    root->addChild(second);
    root->addChild(third);

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 3u);
    EXPECT_EQ(commands[0].geometry->name(), u8"first");
    EXPECT_EQ(commands[1].geometry->name(), u8"second");
    EXPECT_EQ(commands[2].geometry->name(), u8"third");

    // Transparent siblings keep collection order too when equidistant.
    first->setOpacity(0.5f);
    second->setOpacity(0.5f);
    const auto transparent = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(transparent.size(), 3u);
    EXPECT_EQ(transparent[0].geometry->name(), u8"third"); // opaque batch
    EXPECT_FALSE(transparent[0].isTransparent());
    EXPECT_EQ(transparent[1].geometry->name(), u8"first");
    EXPECT_EQ(transparent[2].geometry->name(), u8"second");
}

namespace
{

/**
 * @brief Geometry that counts how often its bound is requested.
 */
class CountingGeometry : public Geometry {
  public:
    mutable int bound_calls = 0;

    /**
     * @brief Counts the request, then defers to the real bound.
     *
     * @return World-space AABB of this geometry.
     */
    Aabbd boundingBox() const override
    {
        ++bound_calls;
        return Geometry::boundingBox();
    }
};

/**
 * @brief Group that counts how often its bound is requested.
 */
class CountingGroup : public Group {
  public:
    mutable int bound_calls = 0;

    /**
     * @brief Counts the request, then defers to the real bound.
     *
     * @return World-space AABB of this subtree.
     */
    Aabbd boundingBox() const override
    {
        ++bound_calls;
        return Group::boundingBox();
    }
};

} // namespace

TEST(SceneTest, CollectCommandsAsksEachLeafForItsOwnBoxOnly)
{
    // The cull reads a row's box, and a row's box is a VALUE (see DrawListBake). A build therefore asks each LEAF for
    // its box in the leaf's OWN frame, and never asks a container: a container's bound re-walks its whole subtree, and
    // doing that per visited node is what made collection quadratic in the node count. Everything a later pass
    // re-reads through the refresh is a revision-keyed cache hit.
    Scene                          scene;
    auto                           root = setIdentityRoot(scene);
    auto                           deep = root;
    sptr<CountingGroup>   counted_container;
    sptr<MatrixTransform> first_transform;
    for (int level = 0; level < 8; ++level) {
        auto transform = vn::make_shared<MatrixTransform>();
        transform->setMatrix(vn::math::translate(Vec3d(0.0, 0.0, -0.1)));
        deep->addChild(transform);
        deep = transform;
        if (level == 0) {
            first_transform = transform;
        }
        if (level == 4) {
            counted_container = vn::make_shared<CountingGroup>();
            deep->addChild(counted_container);
            deep = counted_container;
        }
    }
    const auto leaf = geometryOf(*makeUnitTriangle());
    deep->addChild(leaf);

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(counted_container->bound_calls, 0) << "a container is never asked for a bound";
    EXPECT_EQ(leaf->localBoundsComputationCount(), 1u) << "the build scans the leaf's data box once";

    // A second collection of the same content asks NOTHING expensive: the rows answer for the boxes, and the one
    // refresh a pass runs is a cache hit per leaf - a camera move (a different view over the same rows) is the same.
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(leaf->localBoundsComputationCount(), 1u) << "a pass re-reads the box, the revision-keyed cache answers";
    EXPECT_EQ(counted_container->bound_calls, 0);

    // A placement edit RE-PLACES the rows and measures nothing: the cull still drops the subtree once it is out of
    // view, and the leaf's own box is still the one the build read.
    first_transform->setMatrix(vn::math::translate(Vec3d(4000.0, 0.0, 0.0)));
    EXPECT_TRUE(scene.collectDrawItems(&cam)->empty());
    EXPECT_EQ(leaf->localBoundsComputationCount(), 1u) << "a moved subtree is re-placed, not re-measured";
}

TEST(SceneTest, ALeafThatOnlyAnswersInWorldSpaceStillCulls)
{
    // A Geometry subclass may place itself in ways the engine cannot see inside, so it answers its bound in WORLD
    // space only (Node::subtreeBounds). That answer travels as a VALUE on the row and the fold converts it with the
    // row's own placement, so the cull above it still works - and the select still reads no node (see DrawListBake).
    Scene                          scene;
    auto                           root = setIdentityRoot(scene);
    auto                           deep = root;
    sptr<MatrixTransform> first_transform;
    for (int level = 0; level < 4; ++level) {
        auto transform = vn::make_shared<MatrixTransform>();
        transform->setMatrix(vn::math::translate(Vec3d(0.0, 0.0, -0.1)));
        deep->addChild(transform);
        deep = transform;
        if (level == 0) {
            first_transform = transform;
        }
    }
    auto leaf = vn::make_shared<CountingGeometry>();
    // CountingGeometry is a Geometry subclass, so fill it through the per-channel setter (the Shape converter always
    // returns a plain Geometry).
    leaf->setPositions(packAttribute(makeUnitTriangle()->positions()));
    deep->addChild(leaf);

    Camera cam;
    setupLookAtCamera(cam);
    ASSERT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_GE(leaf->bound_calls, 1) << "the leaf that can only answer in world space is asked for that answer";

    // Culling still works from the value, and an announcement is what makes the next build re-read the answer.
    leaf->setName(u8"culled");
    first_transform->setMatrix(vn::math::translate(Vec3d(4000.0, 0.0, 0.0)));
    EXPECT_TRUE(scene.collectDrawItems(&cam)->empty());
}

namespace
{

/**
 * @brief A camera that sees world x in [3.5, 7.5] and y in [-1.5, 2.5] - the region the invalidation firewalls below move content into (a unit triangle
 *   at the origin is out of view for it). The ortho bounds are CAMERA space, and the eye sits at x = 5.5, so the visible world window is x ~ [3.5, 7.5].
 */
void pointCameraAtX5(Camera& camera)
{
    camera.lookAt(Vec3d(5.5, 0.5, 5.0), Vec3d(5.5, 0.5, 0.0), Vec3d(0.0, 1.0, 0.0));
    camera.setOrthographic(-2.0, 2.0, -2.0, 2.0, 0.5, 100.0);
}

/**
 * @brief A node whose placement lives OUTSIDE the engine's setters - the case Node::announceContentChange() exists for: the node announces its own changes
 *   through the hook.
 */
class ShiftedGroup : public Group {
  public:
    void setShift(double x) noexcept
    {
        shift_ = x;
    }

    Mat4d localTransformMatrix() const override
    {
        return vn::math::translate(Vec3d(shift_, 0.0, 0.0));
    }

  private:
    double shift_ = 0.0;
};

} // namespace

TEST(SceneTest, TheRowsSurviveCameraMovesAndFollowAnnouncements)
{
    // A box in a node's own frame does not depend on the camera, so a CAMERA move must rebuild no rows and re-scan no
    // data box - that is what the row table buys (see DrawListBake): a moved camera pays the view half only. An
    // announcement inside the graph is what makes the next collection build the rows again.
    Scene scene;
    auto  root      = setIdentityRoot(scene);
    auto  container = vn::make_shared<Group>();
    auto  transform = vn::make_shared<MatrixTransform>();
    const auto leaf = geometryOf(*makeUnitTriangle());
    transform->addChild(leaf);
    container->addChild(transform);
    root->addChild(container);

    Camera first;
    setupLookAtCamera(first); // looks at the origin: the unit triangle is in view
    Camera second;
    setupLookAtCamera(second);
    second.setPerspective(70.0, 0.1, 1000.0); // the camera MOVED: same scene, new view

    scene.setContentFrame(1);
    ASSERT_EQ(scene.collectDrawItems(&first)->size(), 1u);
    const std::uint64_t first_bakes = scene.contentBakeCount();
    const std::uint64_t first_scans = leaf->localBoundsComputationCount();
    EXPECT_GT(first_bakes, 0u) << "the first collect builds the rows";

    scene.setContentFrame(2);
    EXPECT_EQ(scene.collectDrawItems(&second)->size(), 1u) << "the triangle is still in view";
    EXPECT_EQ(scene.contentBakeCount(), first_bakes) << "a camera move must not rebuild the rows";
    EXPECT_EQ(leaf->localBoundsComputationCount(), first_scans) << "nor re-scan a data box";

    transform->setMatrix(vn::math::translate(Vec3d(0.0, 0.4, 0.0)));
    scene.setContentFrame(3);
    (void)(*scene.collectDrawItems(&first));
    EXPECT_GT(scene.contentBakeCount(), first_bakes) << "the announcement is what rebuilds the rows";
    EXPECT_EQ(leaf->localBoundsComputationCount(), first_scans) << "and the leaf's own box is still a cache hit";
}

TEST(SceneTest, ASubtreeMovedIntoViewIsNotHiddenByAStaleBox)
{
    // The failure a missed announcement causes is a DISAPPEARING OBJECT, not a slow frame: a stale
    // container box culls content that moved into the camera. The triangle sits at x in [0, 1]
    // (correctly out of view); moving it to x = 5 must bring it back.
    Scene scene;
    auto  root      = setIdentityRoot(scene);
    auto  container = vn::make_shared<Group>();
    auto  transform = vn::make_shared<MatrixTransform>();
    transform->addChild(geometryOf(*makeUnitTriangle()));
    container->addChild(transform);
    root->addChild(container);

    Camera camera;
    pointCameraAtX5(camera);

    scene.setContentFrame(1);
    EXPECT_TRUE(scene.collectDrawItems(&camera)->empty()) << "x in [0, 1] is out of view";

    transform->setMatrix(vn::math::translate(Vec3d(5.0, 0.0, 0.0)));
    scene.setContentFrame(2);
    EXPECT_EQ(scene.collectDrawItems(&camera)->size(), 1u) << "the moved subtree must be found again: a stale box would hide it";
}

TEST(SceneTest, AChildAddedLaterExtendsItsParentsBox)
{
    Scene scene;
    auto  root      = setIdentityRoot(scene);
    auto  container = vn::make_shared<Group>();
    root->addChild(container);

    Camera camera;
    pointCameraAtX5(camera);

    scene.setContentFrame(1);
    EXPECT_TRUE(scene.collectDrawItems(&camera)->empty()) << "an empty container draws nothing";

    auto transform = vn::make_shared<MatrixTransform>();
    transform->setMatrix(vn::math::translate(Vec3d(5.0, 0.0, 0.0)));
    transform->addChild(geometryOf(*makeUnitTriangle()));
    container->addChild(transform);
    scene.setContentFrame(2);
    EXPECT_EQ(scene.collectDrawItems(&camera)->size(), 1u) << "addChild announces: a stale empty box would hide the new child";
}

TEST(SceneTest, AnEditedGeometryAnnouncesItsBoundsThroughItsSetters)
{
    Scene scene;
    auto  root      = setIdentityRoot(scene);
    auto  container = vn::make_shared<Group>();
    auto  transform = vn::make_shared<MatrixTransform>();
    auto  leaf      = geometryOf(*makeUnitTriangle());
    transform->addChild(leaf);
    container->addChild(transform);
    root->addChild(container);

    Camera camera;
    pointCameraAtX5(camera);

    scene.setContentFrame(1);
    EXPECT_TRUE(scene.collectDrawItems(&camera)->empty()) << "x in [0, 1] is out of view";

    // The host replaces the data: the triangle moves +5 on X in the geometry's own frame. setPositions() bumps the
    // shape revision and invalidates bounds itself, and that announcement is what tells every cached box above the
    // leaf to let go.
    leaf->setPositions(
        vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 5.0F, 0.0F, 0.0F, 6.0F, 0.0F, 0.0F, 5.0F, 1.0F, 0.0F }));
    scene.setContentFrame(2);
    EXPECT_EQ(scene.collectDrawItems(&camera)->size(), 1u) << "the data edit must reach the boxes above: an unannounced edit would hide the object";
}

TEST(SceneTest, ACustomPlacementAnnouncesThroughInvalidateBounds)
{
    // A node whose local matrix comes from its own state is outside every built-in setter: the
    // documented hook is Node::announceContentChange(), called after the change - the same announce pattern
    // the rest of the SDK follows (a Geometry shape setter bumps its revision and bounds). The hook is what makes the custom
    // case part of the contract instead of a silent stale box.
    Scene scene;
    auto  root   = setIdentityRoot(scene);
    auto  custom = vn::make_shared<ShiftedGroup>();
    custom->addChild(geometryOf(*makeUnitTriangle()));
    root->addChild(custom);

    Camera camera;
    pointCameraAtX5(camera);

    scene.setContentFrame(1);
    EXPECT_TRUE(scene.collectDrawItems(&camera)->empty()) << "x in [0, 1] is out of view";

    custom->setShift(5.0);
    custom->announceContentChange();
    scene.setContentFrame(2);
    EXPECT_EQ(scene.collectDrawItems(&camera)->size(), 1u) << "the announced custom placement must be picked up";
}

TEST(SceneTest, TheSharedCollectionIsOneListAndTheOwningSpellingCopiesIt)
{
    // The passes of one frame draw the SAME commands, so the engine's pass path takes the list by
    // reference (collectDrawItems): copying it per pass cost an sptr increment per
    // command (three of them) plus a command-sized memcpy, on every pass of every frame, for a list
    // nobody was going to change. What must NOT change is the other half of that contract: a caller
    // that DOES change the list gets its own copy (that is what the pass-level program override relies
    // on, and it must not reach the other passes sharing the frame's walk).
    Scene scene;
    auto  root     = setIdentityRoot(scene);
    auto  triangle = geometryOf(*makeUnitTriangle());
    root->addChild(triangle);

    Camera cam;
    setupLookAtCamera(cam);

    scene.setContentFrame(1);
    const auto first  = scene.collectDrawItems(&cam);
    const auto second = scene.collectDrawItems(&cam);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first.get(), second.get()) << "one walk builds one list, and every pass shares it";
    EXPECT_EQ(first->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 1u) << "the second call reused the frame's list";
    EXPECT_EQ(scene.contentCollectReuseCount(), 1u);

    // The owning spelling hands out a COPY: editing it is a pass' own business.
    auto owned = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(owned.size(), first->size());
    owned[0].opacity = 0.25f;
    owned.clear();
    EXPECT_EQ(first->size(), 1u) << "the shared list is untouched by a caller's own list";
    EXPECT_NE((*first)[0].opacity, 0.25f) << "a pass' edit must not reach the frame's shared list";
    EXPECT_EQ(scene.collectDrawItems(&cam).get(), first.get());

    // Outside a content frame nothing is memoised, so each call builds its own list: a caller that
    // drives the collection itself keeps the plain walk-on-every-call behaviour.
    Scene plain;
    auto  plain_root = setIdentityRoot(plain);
    plain_root->addChild(geometryOf(*makeUnitTriangle()));
    const auto plain_first  = plain.collectDrawItems(&cam);
    const auto plain_second = plain.collectDrawItems(&cam);
    EXPECT_NE(plain_first.get(), plain_second.get());
    EXPECT_EQ(plain.contentCollectCount(), 2u);

    // And a scene with nothing to draw hands out the shared EMPTY list, not a fresh allocation per
    // call: asking "nothing" is the one question a caller asks most often.
    Scene      empty;
    const auto empty_first  = empty.collectDrawItems(&cam);
    const auto empty_second = empty.collectDrawItems(nullptr);
    EXPECT_TRUE(empty_first->empty());
    EXPECT_EQ(empty_first.get(), empty_second.get());
}

TEST(SceneTest, TheLocalDataBoxIsComputedOnceAndRecomputedWhenTheDataChanges)
{
    // A collection pass asks EVERY geometry for its bound on every frame it has to walk the tree — a
    // moving camera fills the frame memo for nothing — and the bound costs a pass over every vertex of
    // the mesh. So the local data box is remembered, keyed by the stream it was computed from and by the
    // geometry's own revision: a writer that announces an edit (the codebase's standing contract) gets a
    // fresh box, and everything else pays one scan instead of one per frame.
    Scene scene;
    auto  root     = setIdentityRoot(scene);
    auto  geometry = vn::make_shared<Geometry>();
    // A writable handle as well as the channel's: announcing an edit is the WRITER's job, and a channel
    // hands its buffer out as const (the geometry reads it, it does not own the edit).
    auto positions = packAttribute(makeUnitTriangle()->positions());
    geometry->setPositions(positions);
    root->addChild(geometry);

    Camera cam;
    setupLookAtCamera(cam);

    EXPECT_EQ(geometry->localBoundsComputationCount(), 0u) << "nothing asked yet, nothing computed";
    ASSERT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(geometry->localBoundsComputationCount(), 1u);

    // A second walk asks for the bound again (the cache lives for one collection) but does not scan the
    // vertices again — this is the per-frame cost the cache removes, not the per-call one.
    ASSERT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(geometry->localBoundsComputationCount(), 1u);

    // Moving the node recomputes nothing: the LOCAL box is what was cached, the world box is derived.
    const Aabbd local = geometry->boundingBox();
    const Aabbd moved = [&] {
        auto transform = vn::make_shared<MatrixTransform>();
        transform->setMatrix(vn::math::translate(Vec3d(0.1, 0.0, 0.0)));
        transform->addChild(geometry);
        root->addChild(transform);
        return geometry->boundingBox();
    }();
    EXPECT_EQ(geometry->localBoundsComputationCount(), 1u) << "a translation is not a data change";
    EXPECT_NEAR(local.center().x, moved.center().x - 0.1, 1e-9) << "and the world box did move";

    // A different SEGMENT of the same buffer is a different stream, so it is a different box: an arena
    // holds several geometries' vertices, and sharing one cached box between them would cull them together.
    // The shape setter bumps the geometry revision itself and the shared stream cache misses on the new slice.
    geometry->setPositions(positions, 0u, 2u);
    ASSERT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(geometry->localBoundsComputationCount(), 2u) << "a changed stream segment re-derives the box";

    // A byte edit announced on the STREAM (`Buffer::edit` / `setRevision`) is a new buffer revision: another miss.
    positions->setRevision(positions->revision() + 1);
    ASSERT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(geometry->localBoundsComputationCount(), 3u);

    // A replaced positions buffer is a new stream identity: the shape setter moves the revision and the box.
    geometry->setPositions(packAttribute(vn::models::Vec3fArray{ vn::math::Vec3f(0, 0, 0), vn::math::Vec3f(2, 0, 0), vn::math::Vec3f(0, 1, 0) }));
    ASSERT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(geometry->localBoundsComputationCount(), 4u);
}

TEST(SceneTest, TheLocalDataBoxCacheKeysOnTheChannelStride)
{
    // The same buffer segment can be read with a different stride: the local-box cache key must include the channel's
    // components, or a geometry whose position channel changed width reuses the box computed for the old width.
    auto buffer   = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F });
    auto geometry = vn::make_shared<Geometry>();
    geometry->addBuffer(0U, AttributeChannel::shared(buffer, 3U));

    const Aabbd three = geometry->localBounds();
    EXPECT_NEAR(three.max().x, 1.0, 1e-9) << "two 3-component vertices span 0..1";
    ASSERT_EQ(geometry->localBoundsComputationCount(), 1u);

    geometry->addBuffer(0U, AttributeChannel::shared(buffer, 4U));
    const Aabbd four = geometry->localBounds();
    EXPECT_EQ(geometry->localBoundsComputationCount(), 2u) << "a changed stride is a different channel shape";
    EXPECT_NEAR(four.max().x, 0.0, 1e-9) << "as one 4-component vertex its xyz is only the first point";
}

TEST(SceneTest, TheFoldedStateAgreesWithTheUpWalkingHelpers)
{
    // The collection folds the shading state a subtree inherits on the way DOWN (one pass, O(1) per node,
    // no ancestor walk and no per-leaf allocation), while StateNode.hpp's helpers compute the same thing by
    // walking UP from the leaf. Two spellings of one rule is one spelling too many unless they are pinned
    // to agree — and this tree makes every override actually override something: two StateNodes with
    // different cull modes and depth, a program on the inner one, a material on the outer one, and a leaf
    // that authors its own material.
    Scene scene;
    auto  root     = setIdentityRoot(scene);
    auto  outer    = vn::make_shared<StateNode>();
    auto  inner    = vn::make_shared<StateNode>();
    auto  geometry = vn::make_shared<Geometry>();
    geometry->setPositions(packAttribute(makeUnitTriangle()->positions()));

    auto outer_material = vn::make_shared<Material>();
    auto own_material   = vn::make_shared<Material>();
    auto inner_program  = flatForwardProgram();
    ASSERT_NE(inner_program, nullptr);

    outer->setCullMode(CullMode::Back);
    outer->setMaterial(outer_material);
    inner->setCullMode(CullMode::Front);
    inner->setDepth(DepthState{ false, false, CompareOp::Always });
    inner->setProgram(inner_program);
    geometry->setMaterial(own_material);

    root->addChild(outer);
    outer->addChild(inner);
    inner->addChild(geometry);

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    const DrawItem& command = commands[0];

    // The folded state, item by item, against the SDK's own up-walking spelling.
    const RenderState         folded   = collectRenderState(geometry.get());
    const ResolvedRenderState expected = effectiveRenderState(geometry.get());
    EXPECT_EQ(command.authored_state, folded) << "the command carries exactly what the fold said";
    const ResolvedCommandState resolved = resolveRenderState(command.authored_state, PassRenderState{}, Topology::Triangles);
    EXPECT_EQ(resolved.state.cullMode, expected.cullMode) << "the DEEPER StateNode's cull mode wins";
    EXPECT_EQ(resolved.state.cullMode, CullMode::Front);
    EXPECT_EQ(resolved.state.depth.test, expected.depth.test);
    EXPECT_EQ(resolved.state.depth.write, expected.depth.write);
    EXPECT_EQ(resolved.state.depth.compare, expected.depth.compare);
    EXPECT_EQ(resolved.state.polygonMode, expected.polygonMode);
    EXPECT_EQ(resolved.state.blend.enabled, expected.blend.enabled);
    EXPECT_EQ(resolved.topology, Topology::Triangles) << "the assembly is the resolved command's, beside the state";
    EXPECT_TRUE(command.authored_state.depth.has_value()) << "explicit depth is authored on a StateNode";

    // The single-valued items: the leaf's own material wins over every ancestor's, the program comes from
    // the nearest ancestor that has one.
    EXPECT_EQ(command.material.asset().get(), own_material.get());
    EXPECT_EQ(command.material.asset().get(), effectiveMaterial(geometry.get()).asset().get());
    EXPECT_EQ(command.program.get(), inner_program.get());
    EXPECT_EQ(command.program.get(), effectiveProgram(geometry.get()).get());

    // With the leaf's own material cleared, the NEAREST ancestor's covers it.
    geometry->setMaterial(nullptr);
    const auto inherited = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(inherited.size(), 1u);
    EXPECT_EQ(inherited[0].material.asset().get(), outer_material.get());
    EXPECT_EQ(inherited[0].material.asset().get(), effectiveMaterial(geometry.get()).asset().get());

    // A hidden StateNode hides its whole subtree (the fold must not outlive the culling decision).
    inner->setVisible(false);
    EXPECT_TRUE(scene.collectDrawItems(&cam)->empty());
}

// ============ Backend diagnostics channel ============

/**
 * @brief There is ONE route: the engine owns it, the backend reports through it.
 *
 * A host holds the engine (not the backend instance) and may install the sink before or after the
 * backend, so the engine owns the one route (see Diagnostics.hpp) and hands it to whichever backend it
 * drives - current or later. That is what makes the engine's count the whole truth: what the backend says
 * and what the engine says land in the same counter, and a backend that goes away does not take the
 * count with it.
 */
TEST(DiagnosticsTest, EngineForwardsSinkToCurrentAndFutureBackend)
{
    auto                          engine = vn::make_shared<RenderEngine>();
    std::vector<RenderDiagnostic> received;
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });

    auto backend = vn::make_shared<MockBackend>();
    engine->setDevice(backend);

    // The backend received the stored sink (installed after setBackend, the
    // engine applies it to the backend it currently holds).
    EXPECT_TRUE(static_cast<bool>(backend->diagnosticSink()));

    // A backend set later gets it too.
    auto later = vn::make_shared<MockBackend>();
    engine->setDevice(later);
    EXPECT_TRUE(static_cast<bool>(later->diagnosticSink()));

    // Emitting on the current backend reaches the host through that one route, and the engine reports
    // the count without listening.
    later->emitDiagnostic(DiagnosticSeverity::Warning, DiagnosticCategory::ShaderFallback, u8"synthetic");
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].severity, DiagnosticSeverity::Warning);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ShaderFallback);
    EXPECT_EQ(received[0].message, u8"synthetic");
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    EXPECT_EQ(later->diagnosticCount(), engine->diagnosticCount()) << "one route means one number, seen from either end";

    // Clearing the sink stops delivery but not counting, and the count belongs to the ENGINE's route: a
    // backend going away does not un-happen what it said.
    engine->setDiagnosticSink({});
    later->emitDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::GeometryRejected, u8"second");
    EXPECT_EQ(received.size(), 1u);
    EXPECT_EQ(engine->diagnosticCount(), 2u);
    engine->setDevice(nullptr);
    EXPECT_EQ(engine->diagnosticCount(), 2u) << "the route is the engine's, so the count outlives the backend";
}

// ============ Collected-content memo (D27) ============

/**
 * @brief The memo is an optimisation the ENGINE opens, not a new default.
 *
 * A caller that drives collectDrawItems() itself (a tool, a test, a
 * hand-rolled loop) must keep the plain "walk the tree on every call"
 * behaviour: nothing is memoised until a content frame is announced, so such a
 * caller cannot silently be served a stale list.
 */
TEST(SceneContentCacheTest, CollectingIsNotMemoisedUntilAContentFrameIsOpen)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"only"));
    Camera cam;
    setupLookAtCamera(cam);

    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 2u);
    EXPECT_EQ(scene.contentCollectReuseCount(), 0u);
}

/**
 * @brief Inside a content frame the list is memoised per VIEW, and the memo
 * ends with the frame.
 *
 * The key is the camera's view (its projection*view and eye), not the camera
 * object: collecting is a pure function of the view, so a second camera set up
 * identically must share the entry — and a camera with a different view (here a
 * camera further back) gets its own, without evicting the first one.
 */
TEST(SceneContentCacheTest, MemoisesPerViewAndLastsUntilTheGraphChanges)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"only"));
    Camera cam_a;
    setupLookAtCamera(cam_a);
    Camera cam_same_view;
    setupLookAtCamera(cam_same_view);
    Camera cam_further;
    cam_further.lookAt(Vec3d(0, 0, 9), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam_further.setPerspective(60.0, 0.1, 1000.0);

    scene.setContentFrame(1);
    EXPECT_EQ(scene.collectDrawItems(&cam_a)->size(), 1u);
    EXPECT_EQ(scene.collectDrawItems(&cam_a)->size(), 1u);
    EXPECT_EQ(scene.collectDrawItems(&cam_same_view)->size(), 1u); // same view: same entry
    EXPECT_EQ(scene.contentCollectCount(), 1u);
    EXPECT_EQ(scene.contentCollectReuseCount(), 2u);

    // A different view is its own entry — and that does not evict the first one
    // (the passes interleave).
    EXPECT_EQ(scene.collectDrawItems(&cam_further)->size(), 1u);
    EXPECT_EQ(scene.collectDrawItems(&cam_a)->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 2u);
    EXPECT_EQ(scene.contentCollectReuseCount(), 3u);

    // Announcing the same frame again is a no-op (every pass may announce it).
    scene.setContentFrame(1);
    EXPECT_EQ(scene.collectDrawItems(&cam_a)->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 2u);

    // The next frame REUSES: the lists outlive the frame for as long as the graph does not change (every node
    // mutator announces one, see Node::announceContentChange - the measured payoff is in
    // MeasureWhatOneCollectionCostsWithACameraThatDoesNotMove).
    scene.setContentFrame(2);
    EXPECT_EQ(scene.collectDrawItems(&cam_a)->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 2u) << "a still frame is a memo lookup, not a walk";

    // AN EDIT ends it: the announcement is what makes the next collection re-walk every view.
    root->children().front()->setOpacity(0.5f);
    scene.setContentFrame(3);
    EXPECT_EQ(scene.collectDrawItems(&cam_a)->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 3u) << "an edit is a new walk";

    // And the scope is still a FRAME: nothing is memoised while no frame is open.
    Scene loose;
    auto  loose_root = setIdentityRoot(loose);
    loose_root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"only"));
    EXPECT_EQ(loose.collectDrawItems(&cam_a)->size(), 1u);
    EXPECT_EQ(loose.collectDrawItems(&cam_a)->size(), 1u);
    EXPECT_EQ(loose.contentCollectCount(), 2u) << "no frame open: every call walks";
}

/**
 * @brief A scene-level edit invalidates the memo, a no-op setter does not, and
 * invalidateContent() is the escape hatch for direct node edits.
 */
TEST(SceneContentCacheTest, SceneLevelEditsInvalidateTheMemo)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"only"));
    Camera cam;
    setupLookAtCamera(cam);

    scene.setContentFrame(1);
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 1u);

    scene.setOpacity(0.5f);
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ((*scene.collectDrawItems(&cam))[0].opacity, 0.5f);
    EXPECT_EQ(scene.contentCollectCount(), 2u);

    // Re-setting the same value is not a content change: an app that re-applies
    // its settings every frame keeps the memo (and with it the single walk).
    scene.setOpacity(0.5f);
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 2u);
    EXPECT_EQ(scene.contentCollectReuseCount(), 2u);

    // A node edited directly (transform / material / attributes) cannot be
    // observed by the scene: invalidateContent() makes it visible at once. The
    // command opacity is the scene multiplier timed this node's own opacity.
    root->children()[0]->setOpacity(0.25f);
    scene.invalidateContent();
    EXPECT_EQ((*scene.collectDrawItems(&cam))[0].opacity, 0.125f);
    EXPECT_EQ(scene.contentCollectCount(), 3u);
}

/**
 * @brief The content announcement is scoped to the ROOT SUBTREE: editing one scene must not end another's memo.
 *
 * The epoch climbs from the edited node to its own root, and a Scene reads only that root. While the epoch was
 * process-wide this was the memo's cross-scene cost: a HUD repainting its digits (or a second document being
 * edited) threw away the main scene's list and made it walk again.
 */
TEST(SceneContentCacheTest, AnEditInOneSceneDoesNotEndAnotherScenesMemo)
{
    Scene scene_a;
    auto  root_a = setIdentityRoot(scene_a);
    root_a->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"a"));
    Scene scene_b;
    auto  root_b = setIdentityRoot(scene_b);
    root_b->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"b"));

    Camera cam;
    setupLookAtCamera(cam);
    scene_a.setContentFrame(1);
    scene_b.setContentFrame(1);

    const auto list_a = scene_a.collectDrawItems(&cam);
    const auto list_b = scene_b.collectDrawItems(&cam);
    ASSERT_NE(list_a, nullptr);
    ASSERT_NE(list_b, nullptr);
    EXPECT_EQ(scene_a.contentCollectCount(), 1u);
    EXPECT_EQ(scene_b.contentCollectCount(), 1u);

    // ONLY A is edited, in the next frame; B is untouched.
    scene_a.setContentFrame(2);
    scene_b.setContentFrame(2);
    root_a->children().front()->setOpacity(0.5f);

    const auto a_after = scene_a.collectDrawItems(&cam);
    const auto b_after = scene_b.collectDrawItems(&cam);
    ASSERT_NE(a_after, nullptr);
    ASSERT_NE(b_after, nullptr);
    EXPECT_EQ(scene_a.contentCollectCount(), 2u) << "the edited scene collects again";
    EXPECT_EQ(scene_b.contentCollectCount(), 1u) << "the untouched scene keeps its walk";
    EXPECT_EQ(b_after.get(), list_b.get()) << "B gets the very same shared list";
    EXPECT_NE(a_after.get(), list_a.get());
    ASSERT_EQ(a_after->size(), 1u);
    EXPECT_FLOAT_EQ((*a_after)[0].opacity, 0.5f);
}

/**
 * @brief The epoch is an aggregate over one subtree: an edit moves the edited node and its ancestors, not siblings.
 */
TEST(SceneContentCacheTest, TheEpochIsScopedToTheEditedNodesAncestors)
{
    Scene scene;
    auto  root   = setIdentityRoot(scene);
    auto  first  = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"first");
    auto  second = makeTriangleNode(Vec3d(1, 0, -2), nullptr, u8"second");
    root->addChild(first);
    root->addChild(second);

    const std::uint64_t root_before   = root->contentEpoch();
    const std::uint64_t first_before  = first->contentEpoch();
    const std::uint64_t second_before = second->contentEpoch();

    first->setOpacity(0.5f);

    EXPECT_GT(root->contentEpoch(), root_before) << "an edit below the root reaches it";
    EXPECT_GT(first->contentEpoch(), first_before) << "the edited node counts its own announcement";
    EXPECT_EQ(second->contentEpoch(), second_before) << "a sibling subtree is not touched";

    // A detached tree has its own count: its edits never reach this scene's root.
    auto                loose_root        = vn::make_shared<Group>();
    const std::uint64_t scene_root_before = root->contentEpoch();
    loose_root->addChild(makeTriangleNode(Vec3d(3, 0, -2), nullptr, u8"loose"));
    loose_root->children().front()->setOpacity(0.25f);
    EXPECT_EQ(root->contentEpoch(), scene_root_before) << "a detached subtree is not this scene's content";
}

/**
 * @brief A detached subtree is nobody's content: editing it does not end any scene's memo.
 */
TEST(SceneContentCacheTest, EditingADetachedSubtreeDoesNotEndTheScenesMemo)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"drawn"));
    Camera cam;
    setupLookAtCamera(cam);
    scene.setContentFrame(1);
    const auto list = scene.collectDrawItems(&cam);
    ASSERT_NE(list, nullptr);
    ASSERT_EQ(list->size(), 1u);

    // A subtree nobody draws, built and edited AFTER the list was collected.
    auto loose_root = vn::make_shared<Group>();
    auto loose      = makeTriangleNode(Vec3d(2, 0, -2), nullptr, u8"loose");
    loose_root->addChild(loose);
    loose->setOpacity(0.25f);

    scene.setContentFrame(2);
    const auto again = scene.collectDrawItems(&cam);
    ASSERT_NE(again, nullptr);
    EXPECT_EQ(scene.contentCollectCount(), 1u) << "a detached edit is not this scene's content";
    EXPECT_EQ(again.get(), list.get());
}

/**
 * @brief Swapping the root is a scene-level change: the old list is never served for the new tree.
 */
TEST(SceneContentCacheTest, SwappingTheRootEndsTheMemo)
{
    Scene scene;
    auto  first_root = setIdentityRoot(scene);
    first_root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"first"));
    Camera cam;
    setupLookAtCamera(cam);
    scene.setContentFrame(1);
    const auto before = scene.collectDrawItems(&cam);
    ASSERT_NE(before, nullptr);
    ASSERT_EQ(before->size(), 1u);
    ASSERT_EQ((*before)[0].geometry->name(), u8"first");

    auto second_root = vn::make_shared<Group>();
    second_root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"second"));
    scene.setRoot(second_root);

    scene.setContentFrame(2);
    const auto after = scene.collectDrawItems(&cam);
    ASSERT_NE(after, nullptr);
    ASSERT_EQ(after->size(), 1u);
    EXPECT_NE(after.get(), before.get()) << "a swapped root is a new list";
    EXPECT_EQ((*after)[0].geometry->name(), u8"second") << "and it is the new tree's content";
    EXPECT_EQ(scene.contentCollectCount(), 2u);
}

/**
 * @brief Every caller gets its own copy of the memoised list.
 *
 * A pass post-processes the list it is handed (the pass-level program override
 * rewrites every command's program), so the memo must not be shared by
 * reference: one pass' edit would otherwise leak into every later pass.
 */
TEST(SceneContentCacheTest, EachCallerGetsItsOwnCopyOfTheMemoisedList)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"only"));
    Camera cam;
    setupLookAtCamera(cam);
    scene.setContentFrame(1);

    auto first = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(first.size(), 1u);
    first[0].opacity = 0.25f;

    const auto second = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(second.size(), 1u);
    EXPECT_EQ(second[0].opacity, 1.0f);
    EXPECT_EQ(scene.contentCollectReuseCount(), 1u);
}

/**
 * @brief A scene-level opacity edit is re-folded through the transforms it covers.
 *
 * The scene's opacity is folded into every row as the root's parent opacity, and no node epoch carries it. It is a
 * fold INPUT, so the incremental path re-folds the existing table in place; the picture follows both the factor and
 * the transform without rebuilding the row table or losing unchanged chunk sharing.
 */
TEST(SceneContentCacheTest, ASceneOpacityEditRefoldsThroughTheContentTransforms)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    root->setOpacity(0.5F);
    root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"tri"));
    Camera cam;
    setupLookAtCamera(cam);

    scene.setContentFrame(1);
    const auto first = scene.collectDrawItems(&cam);
    ASSERT_EQ(first->size(), 1u);
    EXPECT_NEAR((*first)[0].opacity, 0.5F, 1e-5F);
    const auto first_snapshot = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(first_snapshot, nullptr);

    scene.setOpacity(0.25F);
    scene.setContentFrame(2);
    const auto second = scene.collectDrawItems(&cam);
    ASSERT_EQ(second->size(), 1u);
    EXPECT_NEAR((*second)[0].opacity, 0.125F, 1e-5F) << "scene opacity x root opacity must both be folded";
    const vn::math::Point3d placed((*second)[0].model_matrix * vn::math::Point3d(0.0, 0.0, 0.0));
    EXPECT_NEAR(placed.z, -3.0, 1e-9) << "and the child's transform still places it where the tree says";
    const auto second_snapshot = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(second_snapshot, nullptr);
    EXPECT_EQ(second_snapshot->version.table, first_snapshot->version.table)
        << "scene opacity is a fold input, not a table rebuild";
    EXPECT_NE(second_snapshot->version.selection, first_snapshot->version.selection);
    EXPECT_EQ(second_snapshot->version.content, first_snapshot->version.content);
}

// ============ Content layers (which layers a pass draws) ============

/**
 * @brief The mask decides which nodes reach a picture: one AND per node, and a pass is free to draw a part.
 *
 * Layers are the content selection a pass draws with (see Node::setLayers / PassDesc::layer_mask and
 * `.ai/design/graphics-scene.md`): the mask names layers, a node declares which it is in, and a node that
 * declares none is in kDefaultLayer - so declaring the FEW items of a named layer is enough to keep them out
 * of a pass that draws the rest (a shadow pass drawing casters, two passes showing different parts).
 */
TEST(ContentLayersTest, TheMaskDecidesWhichNodesAreCollected)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"ordinary"));
    auto caster = makeTriangleNode(Vec3d(1, 0, -2), nullptr, u8"caster");
    caster->setLayers(1u << 1);
    root->addChild(caster);

    Camera cam;
    setupLookAtCamera(cam);

    EXPECT_EQ(caster->layers().value_or(0u), 1u << 1) << "setLayers() stores the declaration on the node";

    // The default mask draws EVERY layer, so a scene that says nothing about layers draws as it always did.
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 2u) << "kAllLayers is what a caller naming no mask gets";
    EXPECT_EQ(scene.collectDrawItems(&cam, kAllLayers)->size(), 2u);

    // A selective mask leaves the ordinary content (kDefaultLayer) out, which is what makes it worth having: the
    // few nodes that ARE in the named layer are the ones that had to be declared.
    const auto only_casters = (*scene.collectDrawItems(&cam, 1u << 1));
    ASSERT_EQ(only_casters.size(), 1u);
    EXPECT_EQ(only_casters[0].geometry->name(), u8"caster");

    const auto only_ordinary = (*scene.collectDrawItems(&cam, kDefaultLayer));
    ASSERT_EQ(only_ordinary.size(), 1u);
    EXPECT_EQ(only_ordinary[0].geometry->name(), u8"ordinary");

    // Several layers are one mask, not a list of calls.
    EXPECT_EQ((*scene.collectDrawItems(&cam, kDefaultLayer | (1u << 1))).size(), 2u);

    // A mask no node intersects selects nothing - the honest answer, not "everything".
    EXPECT_TRUE(scene.collectDrawItems(&cam, 1u << 20)->empty());
}

/**
 * @brief The mask is part of what the frame's memo is keyed on.
 *
 * Two passes may draw the SAME view through the same camera and still want different lists, so a cache keyed
 * on the view alone would serve one pass the other pass' content - a picture that is right except for a few
 * swapped objects, which is the kind of bug nothing points at.
 */
TEST(SceneContentCacheTest, EveryMutationThatChangesACommandEndsTheMemo)
{
    // 记忆体现在跨帧复用，"有没有东西变了"就是它正确性的全部依据。每一个会改变"收集出来的命令说什么"的内置
    // 改动都必须结束它；漏掉一条，这里就是一张旧表，运行时就是一幅不动的画面。
    //
    // 判据是**指针身份**：同一个 (视图, 掩码) 在没有改动时必须还是那张表，改动之后必须是新的一张。
    const auto build = [] {
        auto scene = vn::make_shared<Scene>();
        auto root  = setIdentityRoot(*scene);
        auto group = vn::make_shared<StateNode>();
        auto leaf  = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"tri");
        group->addChild(leaf);
        root->addChild(group);
        return std::make_tuple(scene, root, group, leaf);
    };
    Camera cam;
    setupLookAtCamera(cam);

    using Mutation             = std::pair<const char*, std::function<void(sptr<Group>&, sptr<StateNode>&, sptr<MatrixTransform>&)>>;
    const Mutation mutations[] = {
        { "a moved transform",   [](auto&,      auto&,       auto& leaf) { leaf->setMatrix(vn::math::translate(Vec3d(0.5, 0, 0))); }   },
        { "a hidden subtree",    [](auto&,      auto&,       auto& leaf) { leaf->setVisible(false); }                                  },
        { "a layer declaration", [](auto&,      auto&,       auto& leaf) { leaf->setLayers(1u << 3); }                                 },
        { "an opacity",          [](auto&,      auto&,       auto& leaf) { leaf->setOpacity(0.5f); }                                   },
        { "a draw order",        [](auto&,      auto&,       auto& leaf) { leaf->setDrawOrder(7); }                                    },
        { "an added child",      [](auto& root, auto&,       auto&) { root->addChild(makeTriangleNode(Vec3d(1, 0, -2), nullptr)); }    },
        { "a removed child",     [](auto& root, auto&,       auto&) { root->removeChild(root->children().front().get()); }             },
        { "a depth state",       [](auto&,      auto& state, auto&) { state->setDepth(DepthState{ true, false, CompareOp::Always }); } },
        { "a cull mode",         [](auto&,      auto& state, auto&) { state->setCullMode(CullMode::None); }                            },
        { "a material",
         [](auto&,                              auto&,       auto& leaf) {
              for (const auto& child : leaf->children()) {
                  if (auto* geometry = dynamic_cast<Geometry*>(child.get()); geometry != nullptr) {
                      geometry->setMaterial(vn::make_shared<Material>());
                  }
              }
          }                                                                      },
        { "a program",
         [](auto&,                              auto&,       auto& leaf) {
              for (const auto& child : leaf->children()) {
                  if (auto* geometry = dynamic_cast<Geometry*>(child.get()); geometry != nullptr) {
                      geometry->setProgram(vn::graphics::unlitForwardProgram());
                  }
              }
          }                                                                      },
    };

    std::uint64_t frame = 0;
    for (const auto& [what, mutate] : mutations) {
        auto [scene, root, state, leaf] = build();
        scene->setContentFrame(++frame);
        const auto before = scene->collectDrawItems(&cam);
        ASSERT_NE(before, nullptr);

        // Nothing changed: the same list comes back (this is what the memo is for).
        scene->setContentFrame(++frame);
        EXPECT_EQ(scene->collectDrawItems(&cam).get(), before.get()) << what << ": an untouched graph reuses";

        mutate(root, state, leaf);

        scene->setContentFrame(++frame);
        const auto after = scene->collectDrawItems(&cam);
        ASSERT_NE(after, nullptr);
        EXPECT_NE(after.get(), before.get()) << what << " must end the memo, or the picture goes stale";
        EXPECT_EQ(scene->contentCollectCount(), 2u) << what << ": one walk before, one after";
    }
}

/**
 * @brief A material's OWN edit ends the memo, and re-sorts the picture.
 *
 * A material is a live object edited through its own setters, so no node mutator announces it and the graph epoch
 * cannot see the change - the publication is what carries it instead: `refreshValues` re-takes the values a row
 * holds, a moved value advances the publication's version, and the memo keyed on that publication misses. The half
 * only a picture shows is the SORT: a draw that becomes Blend has to leave the opaque segment, or it keeps its old
 * slot and is covered by what should be behind it.
 */
TEST(SceneContentCacheTest, AMaterialAlphaModeEditRebatchesAndReorders)
{
    auto scene    = vn::make_shared<Scene>();
    auto root     = setIdentityRoot(*scene);
    auto material = vn::make_shared<Material>();
    // Near and far. While both are opaque the near one is drawn first (front to back); once the NEAR one blends it
    // has to move behind the far one (transparent back to front) - an order only a re-sorted table can produce.
    root->addChild(makeTriangleNode(Vec3d(0, 0, -2), material, u8"near"));
    root->addChild(makeTriangleNode(Vec3d(0, 0, -4), nullptr, u8"far"));
    Camera cam;
    setupLookAtCamera(cam);
    scene->setContentFrame(1);

    const auto opaque = scene->collectDrawItems(&cam);
    ASSERT_EQ(opaque->size(), 2u);
    ASSERT_EQ(scene->contentCollectCount(), 1u);
    EXPECT_FALSE((*opaque)[0].isTransparent());
    EXPECT_EQ((*opaque)[0].geometry->name(), u8"near") << "opaque content sorts front to back";

    material->setAlphaMode(AlphaMode::Blend); // the live object's own setter: nothing announces it on the graph

    scene->setContentFrame(2);
    const auto blended = scene->collectDrawItems(&cam);
    ASSERT_EQ(blended->size(), 2u);
    EXPECT_EQ(scene->contentCollectCount(), 2u) << "a value the row re-takes is a new publication, so the memo ends";
    EXPECT_EQ(scene->contentBakeCount(), 1u) << "a re-sort, not a re-bake of the graph";

    ASSERT_EQ((*blended)[1].material_description != nullptr, true);
    EXPECT_EQ((*blended)[1].material_description->values().alpha_mode, AlphaMode::Blend)
        << "the command carries the values the material holds now, not the ones it was collected with";
    EXPECT_TRUE((*blended)[1].isTransparent()) << "the blended draw moved to the transparent segment";
    EXPECT_EQ((*blended)[1].geometry->name(), u8"near") << "transparent content sorts back to front";
}

TEST(ContentLayersTest, TheMaskIsPartOfWhatTheMemoIsKeyedOn)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"ordinary"));
    Camera cam;
    setupLookAtCamera(cam);
    scene.setContentFrame(1);

    // One mask, asked twice: the frame's memo answers the second time (one walk per view per frame).
    EXPECT_EQ(scene.collectDrawItems(&cam, kDefaultLayer)->size(), 1u);
    EXPECT_EQ(scene.collectDrawItems(&cam, kDefaultLayer)->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 1u);
    EXPECT_EQ(scene.contentCollectReuseCount(), 1u);

    // A DIFFERENT mask over the same view is a different list: the walk happens again, for its own entry.
    EXPECT_TRUE(scene.collectDrawItems(&cam, 1u << 20)->empty());
    EXPECT_EQ(scene.contentCollectCount(), 2u) << "one walk per (view, mask)";
    EXPECT_EQ(scene.contentCollectReuseCount(), 1u);

    // And each key keeps its own answer afterwards, in any order.
    EXPECT_TRUE(scene.collectDrawItems(&cam, 1u << 20)->empty());
    EXPECT_EQ(scene.collectDrawItems(&cam, kDefaultLayer)->size(), 1u);
    EXPECT_EQ(scene.contentCollectCount(), 2u);
    EXPECT_EQ(scene.contentCollectReuseCount(), 3u);
}

/**
 * @brief A declaration covers the subtree, the nearest one wins, and withdrawing it inherits again.
 *
 * The same rule the shading state follows (see StateNode / Scene.cpp's InheritedState): one fold, computed on
 * the way down, so a subtree can be re-declared in one call and un-declared in another.
 */
TEST(ContentLayersTest, TheNearestDeclarationCoversItsSubtree)
{
    Scene scene;
    auto  root  = setIdentityRoot(scene);
    auto  group = vn::make_shared<Group>();
    group->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"inherited"));
    auto overridden = makeTriangleNode(Vec3d(1, 0, -2), nullptr, u8"redeclared");
    overridden->setLayers(1u << 2);
    group->addChild(overridden);
    group->setLayers(1u << 1);
    root->addChild(group);
    root->addChild(makeTriangleNode(Vec3d(-1, 0, -2), nullptr, u8"outside"));

    Camera cam;
    setupLookAtCamera(cam);

    // The parent's declaration covers the child that says nothing; the child that declares its own replaces it.
    EXPECT_EQ(scene.collectDrawItems(&cam)->size(), 3u) << "the default mask still draws all of them";
    auto in_parent_layer = (*scene.collectDrawItems(&cam, 1u << 1));
    ASSERT_EQ(in_parent_layer.size(), 1u);
    EXPECT_EQ(in_parent_layer[0].geometry->name(), u8"inherited");
    auto in_child_layer = (*scene.collectDrawItems(&cam, 1u << 2));
    ASSERT_EQ(in_child_layer.size(), 1u);
    EXPECT_EQ(in_child_layer[0].geometry->name(), u8"redeclared");
    auto ordinary = (*scene.collectDrawItems(&cam, kDefaultLayer));
    ASSERT_EQ(ordinary.size(), 1u);
    EXPECT_EQ(ordinary[0].geometry->name(), u8"outside") << "a node outside the declared subtree is untouched";

    // Withdrawing the declaration puts the subtree back to what it inherited (here: the default layer).
    group->clearLayers();
    EXPECT_EQ(group->layers(), std::nullopt);
    auto after_withdrawal = (*scene.collectDrawItems(&cam, kDefaultLayer));
    EXPECT_EQ(after_withdrawal.size(), 2u) << "the group's own child is ordinary content again";
    EXPECT_TRUE(scene.collectDrawItems(&cam, 1u << 1)->empty()) << "and nothing is left in that layer";
}

/**
 * @brief Visibility and layers are two questions, and neither answers the other.
 *
 * setVisible(false) is "temporarily off" (a host toggle, a LOD swap); a layer is "which part of the content
 * this is" (a property of the content, stated once). A pass draws what is visible AND in its layers.
 */
TEST(ContentLayersTest, VisibilityAndLayersAreTwoQuestions)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  node = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"only");
    node->setLayers(1u << 1);
    root->addChild(node);

    Camera cam;
    setupLookAtCamera(cam);

    EXPECT_EQ(scene.collectDrawItems(&cam, 1u << 1)->size(), 1u);

    node->setVisible(false);
    EXPECT_TRUE(scene.collectDrawItems(&cam, 1u << 1)->empty()) << "hidden wins over the layer";

    node->setVisible(true);
    EXPECT_EQ(scene.collectDrawItems(&cam, 1u << 1)->size(), 1u) << "the layer survived the toggle";
    EXPECT_TRUE(scene.collectDrawItems(&cam, kDefaultLayer)->empty()) << "and the declaration still holds";
}

/**
 * @brief The declaration carries the mask onto the pass it builds, and the plan says so.
 *
 * The mask travels the same way every other pass fact does: `PassDesc` -> the pass the engine registered ->
 * the compiled frame's row. That is what lets a host read a frame and see which layers each pass draws
 * instead of having to remember how the chain was built.
 */
TEST(ContentLayersTest, TheDeclarationCarriesTheMaskOntoThePassAndIntoThePlan)
{
    auto engine = vn::make_shared<RenderEngine>();

    PassDesc direct_desc;
    direct_desc.name = u8"direct";
    RenderPass direct;
    vn::graphics::detail::PassNode::adopt(direct, direct_desc);
    EXPECT_EQ(direct.layerMask(), kAllLayers) << "an unstated mask is every layer";
    direct_desc.layer_mask = 0x3u;
    vn::graphics::detail::PassNode::adopt(direct, direct_desc);
    EXPECT_EQ(direct.layerMask(), 0x3u);

    PassDesc desc;
    desc.name       = u8"declared";
    desc.layer_mask = 0x9u;
    vn::test::registerPassForTest(engine, desc);

    const FrameTable plan = engine->frameTable();
    ASSERT_EQ(plan.passes.size(), 1u);
    EXPECT_EQ(plan.passes[0].pass->layerMask(), 0x9u) << "the descriptor's mask is the pass' mask";
    EXPECT_EQ(plan.passes[0].layer_mask, 0x9u) << "and the frame's row states it";

    // The dump carries it for a pass that says something other than the default, and stays quiet for the rest.
    const std::string one_pass = plan.describe().as_std_str();
    EXPECT_NE(one_pass.find("layers=0x9"), std::string::npos) << one_pass;
    vn::test::clearPassesForTest(engine);
    (void)vn::test::applyPassForTest(engine, vn::graphics::PassDesc{}, 0);
    EXPECT_EQ(engine->frameTable().describe().as_std_str().find("layers="), std::string::npos) << "a pass drawing every layer says nothing about them";
}

/**
 * @brief A recipe states its content selection once, and the chain's content passes all draw it.
 *
 * The shadow pass is why this is a property of the RECIPE and not of each pass: what the picture does not show
 * must not cast either, and a chain where one content pass forgot the mask would draw a shadow of content the
 * picture leaves out.
 */
TEST(ContentLayersTest, ARecipeStampsItsMaskOnEveryContentPassButNotOnTheOverlays)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    setIdentityRoot(*content)->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"only"));
    auto cam = vn::make_shared<Camera>();
    setupLookAtCamera(*cam);

    BuiltinPipelineDesc options;
    options.camera              = cam;
    options.content             = content;
    options.layer_mask          = 1u << 1;
    options.gizmo.source_camera = cam;

    auto pipeline = BuiltinPipeline::build(engine, options);
    ASSERT_NE(pipeline, nullptr);

    std::size_t content_passes = 0;
    std::size_t overlay_passes = 0;
    for (const PassRow& pass : engine->frameTable().passes) {
        if (pass.pass == pipeline->passByRole(BuiltinPipeline::kGizmoRole).get()) {
            EXPECT_EQ(pass.layer_mask, kAllLayers) << "an overlay is UI: the content selection must not hide it";
            ++overlay_passes;
            continue;
        }
        if (pass.content == content.get()) {
            EXPECT_EQ(pass.layer_mask, 1u << 1) << "a content pass of the chain draws the recipe's layers";
            ++content_passes;
        }
    }
    EXPECT_EQ(content_passes, 1u) << "the forward path's window pass";
    EXPECT_EQ(overlay_passes, 1u) << "the gizmo overlay the recipe asked for";
}

/**
 * @brief A content pass whose mask selects nothing is legal, draws nothing, and says so once.
 *
 * The declaration is the host's to make (0 selects no layer), so the frame runs it and issues no command -
 * "it ran and had nothing" rather than a silent empty picture. What it does NOT do is repeat itself: the frame
 * plan's problems are reported once per episode, so a steady frame says nothing.
 */
TEST(ContentLayersTest, APassThatSelectsNoLayerDrawsNothingAndSaysSoOnce)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"only"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    PassDesc pass_desc;
    pass_desc.name       = u8"blind";
    pass_desc.camera     = camera;
    pass_desc.layer_mask = 0u;
    pass_desc.content    = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::ContentSkipped), 0u) << "nothing ran yet";

    (void)scene->publish(); // the host's verb (see Scene::publish)
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::ContentSkipped), 1u);
    ASSERT_FALSE(backend->draw_item_counts.empty());
    EXPECT_EQ(backend->draw_item_counts.back(), 0u) << "the pass ran and issued a draw packet with no command in it";

    // The same declaration, the same frame: the episode has been said.
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::ContentSkipped), 1u) << "one condition, one report";

    ASSERT_EQ(engine->frameTable().passes.size(), 1u);
    EXPECT_EQ(engine->frameTable().passes[0].layer_mask, 0u) << "the plan still states the declaration";
}

// ============ Draw order (where a subtree's draws sit inside one pass) ============

/**
 * @brief The declared draw order is the outer key of the sort: higher is drawn later, whatever the tree says.
 *
 * With nothing declared the picture is the one this collection has always produced (the traversal order, kept
 * by a stable sort), and a declaration only says WHERE in that list a subtree's draws belong - which is how
 * content that must land on top of the rest (an outline, a decal, a highlight) is expressed without a pass of
 * its own.
 */
TEST(DrawOrderTest, TheDeclaredOrderIsTheOuterKeyOfTheSort)
{
    Scene scene;
    auto  root  = setIdentityRoot(scene);
    // All three at the SAME depth, so the declaration is the only thing that can move them.
    auto first  = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"first");
    auto second = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"second");
    auto third  = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"third");
    root->addChild(first);
    root->addChild(second);
    root->addChild(third);

    Camera cam;
    setupLookAtCamera(cam);
    const auto order = [](const std::vector<DrawItem>& commands) {
        std::string text;
        for (const DrawItem& command : commands) {
            if (!text.empty()) {
                text += ",";
            }
            text += command.geometry->name().as_std_str();
        }
        return text;
    };

    EXPECT_EQ(order((*scene.collectDrawItems(&cam))), "first,second,third") << "nobody declared one: the traversal order decides, and the sort is stable";

    // A higher order is drawn LATER - the subtree added first comes out last.
    first->setDrawOrder(2);
    EXPECT_EQ(order((*scene.collectDrawItems(&cam))), "second,third,first");
    EXPECT_EQ((*scene.collectDrawItems(&cam)).back().draw_order, 2) << "the command carries the resolved order";

    // A lower one is drawn EARLIER (negative orders are as legal as positive ones).
    third->setDrawOrder(-1);
    EXPECT_EQ(order((*scene.collectDrawItems(&cam))), "third,second,first");

    // Withdrawing the declarations puts the picture back where it started.
    first->clearDrawOrder();
    third->clearDrawOrder();
    EXPECT_EQ(order((*scene.collectDrawItems(&cam))), "first,second,third");
}

/**
 * @brief A declared order leapfrogs the batches, because it is the OUTER key.
 *
 * The collection draws opaque content before transparent content (transparent needs painter's order), so an
 * opaque draw could never land on top of a transparent one - which is exactly what a highlight or an outline
 * must do. INSIDE one order the old picture still holds; the leapfrog is what the declaration buys.
 */
TEST(DrawOrderTest, ADrawOrderLeapfrogsTheTransparentBatch)
{
    Scene scene;
    auto  root  = setIdentityRoot(scene);
    auto  plain = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"plain");
    auto  glass = makeTriangleNode(Vec3d(0, 0, -4), nullptr, u8"glass");
    glass->setOpacity(0.5f);
    auto highlight = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"highlight");
    root->addChild(plain);
    root->addChild(glass);
    root->addChild(highlight);

    Camera cam;
    setupLookAtCamera(cam);
    const auto order = [](const std::vector<DrawItem>& commands) {
        std::string text;
        for (const DrawItem& command : commands) {
            if (!text.empty()) {
                text += ",";
            }
            text += command.geometry->name().as_std_str();
        }
        return text;
    };

    EXPECT_EQ(order((*scene.collectDrawItems(&cam))), "plain,highlight,glass") << "no declarations: opaque (near to far), then transparent";

    highlight->setDrawOrder(1);
    EXPECT_EQ(order((*scene.collectDrawItems(&cam))), "plain,glass,highlight")
        << "the highlight is opaque and still lands AFTER the transparent draw - that is the point of the key";

    // Inside one order nothing changed: the transparent draw is still last among its own order.
    glass->setDrawOrder(0);
    EXPECT_EQ(order((*scene.collectDrawItems(&cam))), "plain,glass,highlight");
}

/**
 * @brief The declaration covers the subtree, the nearest one wins, and withdrawing it inherits again.
 *
 * The same fold the layers and the shading state follow (see Scene.cpp's InheritedState): one rule, one
 * implementation, so a group can be moved as a unit and a child can still say otherwise.
 */
TEST(DrawOrderTest, TheNearestDeclarationCoversItsSubtree)
{
    Scene scene;
    auto  root       = setIdentityRoot(scene);
    auto  group      = vn::make_shared<Group>();
    auto  inherited  = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"inherited");
    auto  overridden = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"overridden");
    group->addChild(inherited);
    group->addChild(overridden);
    root->addChild(group);

    Camera cam;
    setupLookAtCamera(cam);
    const auto resolved_order = [&scene, &cam](vn::rptr<const Geometry> geometry) {
        // The shared list is held for the loop: a range-for over `*temporary` would let the shared_ptr die with
        // the init-statement and leave the loop reading a freed list (this scene opens no content frame, so no
        // memo holds it either).
        const auto commands = scene.collectDrawItems(&cam);
        for (const DrawItem& command : *commands) {
            if (command.geometry.get() == geometry) {
                return command.draw_order;
            }
        }
        return -999;
    };
    const auto geometry_of = [](const sptr<MatrixTransform>& node) {
        vn::rptr<const Geometry> geometry = nullptr;
        for (const auto& child : node->children()) {
            if (const auto* leaf = dynamic_cast<const Geometry*>(child.get())) {
                geometry = leaf;
            }
        }
        return geometry;
    };

    group->setDrawOrder(3);
    EXPECT_EQ(group->drawOrder().value_or(0), 3) << "the declaration is on the group";
    EXPECT_EQ(resolved_order(geometry_of(inherited)), 3) << "the child that says nothing inherits it";
    EXPECT_EQ(resolved_order(geometry_of(overridden)), 3);

    overridden->setDrawOrder(-2);
    EXPECT_EQ(resolved_order(geometry_of(inherited)), 3) << "the group is untouched by its child's declaration";
    EXPECT_EQ(resolved_order(geometry_of(overridden)), -2) << "the nearest declaration wins";

    overridden->clearDrawOrder();
    EXPECT_EQ(resolved_order(geometry_of(overridden)), 3) << "withdrawn: it inherits again";
    EXPECT_EQ(overridden->drawOrder(), std::nullopt);

    group->clearDrawOrder();
    EXPECT_EQ(resolved_order(geometry_of(inherited)), 0) << "nothing declared anywhere: the default";
}

/**
 * @brief The declaration also works ON the drawable, which is where a single object's order belongs.
 *
 * The value is a `Node`'s, not a group's: a leaf that declares one is drawn where it says, and being inside a
 * group that declared another one is not a contradiction - the nearest declaration wins, so the leaf's own is
 * the answer. (This is the shape a highlight uses: one geometry, not a subtree.)
 */
TEST(DrawOrderTest, TheDeclarationAppliesAtTheDrawableToo)
{
    Scene scene;
    auto  root                                  = setIdentityRoot(scene);
    auto  plain                                 = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"plain");
    auto  marked                                = makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"marked");
    // The geometry is the drawn node; the helper's MatrixTransform is its parent. Declaring on the LEAF itself
    // is what this pins (the cases above declare on a parent and read the inherited value).
    vn::rptr<const Geometry> marked_geometry = nullptr;
    for (const auto& child : marked->children()) {
        if (const auto* leaf = dynamic_cast<const Geometry*>(child.get())) {
            marked_geometry = leaf;
        }
    }
    ASSERT_NE(marked_geometry, nullptr);
    const_cast<Geometry*>(marked_geometry)->setDrawOrder(5);

    root->addChild(plain);
    root->addChild(marked);

    Camera cam;
    setupLookAtCamera(cam);
    const auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 2u);
    EXPECT_EQ(commands[0].geometry->name(), u8"plain") << "the marked one is drawn later, by its own declaration";
    EXPECT_EQ(commands[1].geometry->name(), u8"marked");
    EXPECT_EQ(commands[1].draw_order, 5) << "the leaf's own declaration is the command's order";
}

/**
 * @brief Several passes over one scene share one walk per view per frame.
 *
 * This is the D27 fix: a multi-pass pipeline that draws the same scene through
 * the same camera several times per frame (G-buffer producer, its lighting
 * consumer, ...) used to walk the whole tree once per pass; now it walks once
 * per VIEW (the camera the pass uses), and each frame walks again because the
 * host edits the scene between frames.
 */
TEST(RenderEngineTest, PassesSharingSceneAndCameraCollectOncePerCameraPerFrame)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -2), nullptr, u8"only"));
    auto cam_a = vn::make_shared<Camera>();
    setupLookAtCamera(*cam_a);
    // A genuinely different view (a shadow / reflection camera, say): an
    // identical view would legitimately share the first camera's entry.
    auto cam_b = vn::make_shared<Camera>();
    cam_b->lookAt(Vec3d(0, 0, 9), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    cam_b->setPerspective(60.0, 0.1, 1000.0);

    PassDesc a_desc;
    a_desc.camera  = cam_a;
    a_desc.content = scene;
    PassDesc b_desc;
    b_desc.camera  = cam_a;
    b_desc.content = scene;
    PassDesc c_desc;
    c_desc.camera  = cam_b;
    c_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(a_desc), 0);
    (void)vn::test::applyPassForTest(engine, std::move(b_desc), 1);
    (void)vn::test::applyPassForTest(engine, std::move(c_desc), 2);
    (void)scene->publish(); // the host's verb (see Scene::publish)

    // Deltas: the pre-frame warm-up also executes passes and collects.
    // The ENGINE is the one that collects now (its frames are answered by the content's mirror), so the memo's
    // witnesses are read from it - the same numbers, from the side that does the work.
    const auto walks_before  = engine->contentCollectCount();
    const auto reuses_before = engine->contentCollectReuseCount();

    // Each pass is described ONCE per frame: the compile describes it into the frame's value and the run announces
    // that value (see RenderEngine::buildFrameValue) - so the reuses are exactly the passes that shared the walk
    // this frame: pass_b's.
    engine->frame();
    EXPECT_EQ(engine->contentCollectCount() - walks_before, 2u);       // one per view
    EXPECT_EQ(engine->contentCollectReuseCount() - reuses_before, 1u); // pass_b reused pass_a's

    // THE NEXT FRAME REUSES, because nothing in the graph changed: the memo outlives one frame and every view's
    // list is dropped only when the graph announces a change (Node::announceContentChange).
    engine->frame();
    EXPECT_EQ(engine->contentCollectCount() - walks_before, 2u) << "a still frame costs no walk";
    EXPECT_EQ(engine->contentCollectReuseCount() - reuses_before, 4u) << "every pass answered from the memo";

    // An EDIT is what buys the walk: one node setter, one announcement, one fresh list per view.
    root->addChild(makeTriangleNode(Vec3d(0.5, 0, -2), nullptr, u8"added"));
    (void)scene->publish(); // an edit is what the next frame draws, because the host published it
    engine->frame();
    EXPECT_EQ(engine->contentCollectCount() - walks_before, 4u) << "an edited frame collects again";
    EXPECT_EQ(engine->contentCollectReuseCount() - reuses_before, 5u)
        << "an edit drops every entry, so only the pass sharing a view with a walk in the same frame reuses one";
}

TEST(RenderEngineTest, AFrameLandedInsideAnEditBatchDrawsTheStateTheBatchStartedFrom)
{
    // THE ROBOT CASE (design C18): a configuration is seventy poses, and a frame that drew half of them would be a WRONG
    // picture. So the batch brackets the frames: every frame asked for inside it draws what the batch started from, and
    // the whole thing lands in the frame after it - as one publication, because the version a mirror compares is held
    // still until then.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    auto joint = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"joint");
    root->addChild(joint);
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    const auto joint_x = [&engine]() {
        // Held BY NAME: `*collect(...)` inside a range-for would be a reference into a list whose shared_ptr is already
        // gone (design 6.11), and the picture is read here on every frame.
        const auto& draws = engine->frameDescription().passes.at(0).draw;
        if (!draws.has_value() || draws->packets.empty() || draws->packets[0].commands == nullptr) {
            return -1000.0;
        }
        const std::shared_ptr<const std::vector<DrawItem>> list = draws->packets[0].commands;
        return list->empty() ? -1000.0 : (*list)[0].model_matrix.element(0, 3);
    };

    // THE HOST PUBLISHES BEFORE EACH FRAME (see Scene::publish), exactly as SceneView::publishContent does; inside the
    // batch the answer is `InsideBatch` and the picture the batch started from stays the one a frame takes.
    ASSERT_EQ(scene->publish().status, ScenePublishStatus::Posted);
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_NEAR(joint_x(), 0.0, 1e-9);

    scene->beginEdit();
    joint->setMatrix(vn::math::translate(0.4, 0.0, -3.0)); // half a configuration
    EXPECT_EQ(scene->publish().status, ScenePublishStatus::InsideBatch);
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_NEAR(joint_x(), 0.0, 1e-9) << "a frame inside the batch draws the state the batch started from";

    joint->setMatrix(vn::math::translate(0.8, 0.0, -3.0)); // the other half
    EXPECT_EQ(scene->publish().status, ScenePublishStatus::InsideBatch);
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_NEAR(joint_x(), 0.0, 1e-9) << "still: nothing of the batch has been published";

    scene->endEdit();
    ASSERT_EQ(scene->publish().status, ScenePublishStatus::Posted);
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_NEAR(joint_x(), 0.8, 1e-9) << "the whole batch lands in ONE frame";

    // AND EVERYTHING IS ORDINARY AGAIN: one edit, one publish, one frame, visible at once.
    joint->setMatrix(vn::math::translate(0.2, 0.0, -3.0));
    (void)scene->publish();
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_NEAR(joint_x(), 0.2, 1e-9);
}

TEST(RenderEngineTest, ADrawingPassAfterAPassThatIssuesNothingStillExpands)
{
    // A pass that issues nothing still has a description entry (it ran and has no draw). The engine half's expansion
    // must index each described pass by the entry the content half actually wrote, not by position in a dense list:
    // otherwise a drawing pass after a silent one is never expanded and draws nothing.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    ASSERT_TRUE(scene->publish().posted());
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    PassDesc silent;
    silent.name    = u8"silent";
    silent.kind    = DrawKind::Scene;
    silent.order   = 0;
    silent.camera  = camera;
    silent.content = nullptr; // issues nothing at all
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(silent), 0), nullptr);

    PassDesc drawing;
    drawing.name    = u8"drawing";
    drawing.kind    = DrawKind::Scene;
    drawing.order   = 10;
    drawing.camera  = camera;
    drawing.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(drawing), 10), nullptr);

    ASSERT_TRUE(engine->frame().ran());
    const FrameDescription& frame = engine->frameDescription();
    ASSERT_EQ(frame.passes.size(), 2u);
    EXPECT_FALSE(frame.passes[0].draw.has_value()) << "the silent pass still has its entry, with no description";
    ASSERT_TRUE(frame.passes[1].draw.has_value());
    ASSERT_FALSE(frame.passes[1].draw->packets.empty());
    ASSERT_NE(frame.passes[1].draw->packets[0].commands, nullptr)
        << "the drawing pass after the silent one must be expanded";
    EXPECT_EQ(frame.passes[1].draw->packets[0].commands->size(), 1u);
}

TEST(RenderEngineTest, AHiddenScenePublishesAnEmptyPicture)
{
    // The scene's own visibility gated the collection, the box and the ray walks but never the
    // publication, so a hidden scene kept being DRAWN while every query said "nothing". The publication is the
    // picture, so the flag has to reach it - and hiding must not withdraw residency (the entry stays held by the live
    // objects, the same share story VkResidencyTest's hidden-content cases pin down).
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    const auto command_count = [&engine]() -> std::size_t {
        const auto& draws = engine->frameDescription().passes.at(0).draw;
        if (!draws.has_value() || draws->packets.empty() || draws->packets[0].commands == nullptr) {
            return 0;
        }
        return draws->packets[0].commands->size();
    };

    ASSERT_TRUE(scene->publish().posted());
    ASSERT_TRUE(engine->frame().ran());
    ASSERT_EQ(command_count(), 1u);

    scene->setVisible(false);
    EXPECT_TRUE(scene->collectDrawItems(camera.get())->empty()) << "the query says nothing";
    EXPECT_TRUE(scene->publish().posted()) << "a hidden scene posts the empty picture";
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(command_count(), 0u) << "and the picture a frame draws says the same";

    // THE STEADY STATE OF "NOTHING TO DRAW" IS FREE: the version moved once, when the table emptied, so a second
    // publish while hidden is `Unchanged` and no new empty publication is built per frame.
    EXPECT_EQ(scene->publish().status, ScenePublishStatus::Unchanged);
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(command_count(), 0u);

    scene->setVisible(true);
    EXPECT_TRUE(scene->publish().posted());
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(command_count(), 1u) << "showing it again draws the content it never lost";
}

TEST(RenderEngineTest, AHiddenRootPublishesAnEmptyPictureAndStaysSteady)
{
    // A ROOT's own visibility prunes the whole tree just like the scene's flag: the collection, the publication and
    // the frame all answer the same empty picture, and a steady hidden root is one posted empty snapshot, not a
    // rebuild per frame.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    const auto command_count = [&engine]() -> std::size_t {
        const auto& draws = engine->frameDescription().passes.at(0).draw;
        if (!draws.has_value() || draws->packets.empty() || draws->packets[0].commands == nullptr) {
            return 0;
        }
        return draws->packets[0].commands->size();
    };

    ASSERT_TRUE(scene->publish().posted());
    ASSERT_TRUE(engine->frame().ran());
    ASSERT_EQ(command_count(), 1u);

    root->setVisible(false);
    EXPECT_TRUE(scene->collectDrawItems(camera.get())->empty()) << "a hidden root draws nothing";
    ASSERT_TRUE(scene->publish().posted()) << "the first hidden publication posts the empty picture";
    EXPECT_EQ(scene->publish().status, ScenePublishStatus::Unchanged) << "and the steady hidden root is not rebuilt";
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(command_count(), 0u);

    root->setVisible(true);
    ASSERT_TRUE(scene->publish().posted());
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(command_count(), 1u) << "showing the root restores the content it never lost";
}

TEST(RenderEngineTest, TheAnsweredFramesCameraIsWhatAPointerQueryShouldAimWith)
{
    // THE ENGINE HANDS OUT THE PICTURE'S CAMERA (design N17): the pass that presents the area is the picture, so its
    // camera - taken when the frame was built - is what a pointer query must aim with once that frame is answered.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));

    auto surface = engine->createArea(engine);
    auto view    = vn::make_shared<SceneView>();
    view->setEngine(engine);
    // A view's picture is a CHAIN (a view with none presents nowhere), so this asks for the default one before the area
    // can declare it - the same path a host takes in its first attach. The chain's passes draw THIS view's camera.
    ASSERT_NE(buildFor(*view, engine), nullptr);
    ASSERT_TRUE(surface->present(*view));
    const Camera& picture_camera = *view->camera();

    EXPECT_FALSE(engine->presentedCamera().has_value()) << "no frame has been answered yet";
    ASSERT_TRUE(engine->frame().ran());
    const auto answered = engine->presentedCamera();
    ASSERT_TRUE(answered.has_value()) << "something presents this area, so the frame has a picture";
    EXPECT_NEAR(answered->eye.x, picture_camera.eye().x, 1e-9);
    EXPECT_NEAR(answered->eye.y, picture_camera.eye().y, 1e-9);
    EXPECT_NEAR(answered->eye.z, picture_camera.eye().z, 1e-9);
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            EXPECT_DOUBLE_EQ(answered->projection.element(row, column),
                             picture_camera.projectionMatrix().element(row, column));
        }
    }

    // A camera that moved between frames is the NEXT frame's picture, not this one's: the value follows the answer.
    view->camera()->lookAt(Vec3d(9, 9, 9), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    ASSERT_TRUE(engine->frame().ran());
    const auto moved = engine->presentedCamera();
    ASSERT_TRUE(moved.has_value());
    EXPECT_NEAR(moved->eye.x, 9.0, 1e-6);
}

TEST(RenderEngineTest, TheFrameResultIsThePictureThatWasAnswered)
{
    // ONE VALUE PER ANSWERED FRAME (design F12 / I7): which publication the picture came from, which camera took it,
    // what the frame consisted of and what it reported. A query aims with it; a host gates on it; and before any frame
    // is answered it says so instead of presenting zeros as facts.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    EXPECT_FALSE(engine->frameResult().answered()) << "nothing has been answered yet";
    EXPECT_FALSE(engine->frameResult().query.snapshot.valid());
    EXPECT_FALSE(engine->frameResult().query.view.camera.present);

    auto       scene = vn::make_shared<Scene>();
    const auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));

    auto surface = engine->createArea(engine);
    auto view    = vn::make_shared<SceneView>();
    view->setEngine(engine);
    ASSERT_TRUE(view->setScene(scene).bound()); // the view's picture is THIS scene: publishContent publishes what the chain draws
    ASSERT_NE(buildFor(*view, engine), nullptr);
    ASSERT_TRUE(surface->present(*view));

    // THE HOST VERB: a frame draws a PUBLICATION, so the content thread publishes before asking for the frame.
    view->publishContent();
    const SceneSnapshotRef drawn = scene->publishedSnapshot();
    ASSERT_TRUE(drawn.valid());
    const std::size_t diagnostics_before = engine->diagnosticCount();

    ASSERT_TRUE(engine->frame().ran());
    const FrameResult result = engine->frameResult();
    EXPECT_TRUE(result.answered());
    EXPECT_EQ(result.frame, engine->frameNumber());
    EXPECT_EQ(result.present, engine->presentRecord().outcome) << "one answer, both spellings agree";
    EXPECT_EQ(result.query.snapshot.revision(), drawn.revision()) << "the picture the frame actually drew";
    ASSERT_TRUE(result.query.view.camera.present);
    EXPECT_NEAR(result.query.view.camera.eye.z, view->camera()->eye().z, 1e-9) << "the camera that picture was taken with";
    EXPECT_GE(result.passes, 1u) << "a frame with a presenting pass has at least one pass";
    EXPECT_GE(result.draws, 1u) << "the triangle is drawn";
    EXPECT_EQ(result.diagnostics, engine->diagnosticCount() - diagnostics_before) << "the frame's own share of the reports";

    // A PUBLICATION THAT LANDS BETWEEN FRAMES IS THE NEXT ANSWER'S PICTURE: the value describes ONE answered frame.
    root->addChild(makeTriangleNode(Vec3d(0.5, 0, -3), nullptr, u8"second"));
    ASSERT_EQ(scene->publish().status, ScenePublishStatus::Posted);
    EXPECT_EQ(engine->frameResult().query.snapshot.revision(), drawn.revision())
        << "nothing has been answered since; the published picture is not retroactively this frame's";

    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->frameResult().query.snapshot.revision(), scene->publishedSnapshot().revision());
    EXPECT_NE(engine->frameResult().query.snapshot.revision(), drawn.revision());
}

TEST(CameraSnapshotTest, TheSnapshotsRayIsTheCamerasOwnRay)
{
    // THE VALUE ANSWERS THE PICTURE'S OWN QUESTION (design N17): which world ray does this picture see through this
    // point. It must agree with the camera it came from - otherwise a query that aims with the answered frame would
    // disagree with the picture that frame has on screen.
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera); // eye (0,0,5), fov 60, shape 1

    const CameraSnapshot picture = CameraSnapshot::of(*camera);
    ASSERT_TRUE(picture.present);
    for (const Vec2d screen01 : { Vec2d(0.5, 0.5), Vec2d(0.25, 0.75), Vec2d(0.9, 0.1) }) {
        const std::optional<vn::geom::spatial::Rayd> ray = picture.screenRay(screen01);
        ASSERT_TRUE(ray.has_value()) << "a picture holds a camera, so it answers";
        const auto own = camera->screenToWorldRay(screen01);
        EXPECT_NEAR(ray->direction.x, own.direction.x, 1e-9);
        EXPECT_NEAR(ray->direction.y, own.direction.y, 1e-9);
        EXPECT_NEAR(ray->direction.z, own.direction.z, 1e-9);
        // A perspective's ray starts AT the eye: the near plane is where the picture is sampled, not where it begins.
        EXPECT_NEAR(ray->origin.x, own.origin.x, 1e-9);
        EXPECT_NEAR(ray->origin.y, own.origin.y, 1e-9);
        EXPECT_NEAR(ray->origin.z, own.origin.z, 1e-9);
    }

    // ORTHOGRAPHIC: the ray's DIRECTION is the view's and its origin travels across the window, on the NEAR plane -
    // the projection's own end, not a depth borrowed from another convention. The camera's own ray
    // IS this snapshot's ray, origin included, because both call the one implementation.
    camera->setOrthographic(-4.0, 4.0, -3.0, 3.0, 0.1, 100.0);
    const CameraSnapshot ortho = CameraSnapshot::of(*camera);
    for (const Vec2d screen01 : { Vec2d(0.5, 0.5), Vec2d(0.2, 0.8) }) {
        const std::optional<vn::geom::spatial::Rayd> ray = ortho.screenRay(screen01);
        ASSERT_TRUE(ray.has_value());
        const auto own = camera->screenToWorldRay(screen01);
        EXPECT_NEAR(ray->direction.x, own.direction.x, 1e-9);
        EXPECT_NEAR(ray->direction.y, own.direction.y, 1e-9);
        EXPECT_NEAR(ray->direction.z, own.direction.z, 1e-9);
        EXPECT_NEAR(ray->origin.x, own.origin.x, 1e-9) << "one ray implementation: the origin agrees too";
        EXPECT_NEAR(ray->origin.y, own.origin.y, 1e-9);
        EXPECT_NEAR(ray->origin.z, own.origin.z, 1e-9);
        const Vec3d origin(ray->origin.x, ray->origin.y, ray->origin.z);
        const Vec3d direction(ray->direction.x, ray->direction.y, ray->direction.z);
        // And the starting point is EXACTLY ON THE NEAR PLANE: everything the picture shows is in FRONT of the ray,
        // which is what a pick needs (a clip-depth guess put the origin at the MIDDLE of the range instead, and a
        // fitted model sat behind it). The centre pixel starts there too - its line happens to pass through the eye,
        // but geometry between the eye and the near plane is clipped out of the picture, so a ray from the eye would
        // pick what the picture does not show.
        const Vec3d eye = camera->eye();
        const double along = ((origin.x - eye.x) * direction.x) + ((origin.y - eye.y) * direction.y) + ((origin.z - eye.z) * direction.z);
        EXPECT_NEAR(along, camera->nearPlane(), 1e-9) << "an orthographic ray starts where the pixel crosses the near plane";
    }
    const std::optional<vn::geom::spatial::Rayd> centre = ortho.screenRay(Vec2d(0.5, 0.5));
    ASSERT_TRUE(centre.has_value());
    EXPECT_NEAR(centre->origin.z, camera->eye().z - camera->nearPlane(), 1e-9) << "the centre pixel starts on the near plane, not at the eye";

    // An empty snapshot answers nothing, which is how a query knows to keep the live camera.
    EXPECT_FALSE(CameraSnapshot{}.screenRay(Vec2d(0.5, 0.5)).has_value());
}

TEST(CameraSnapshotTest, AFarFromOriginPerspectiveStillAnswersItsRay)
{
    // A VALID CAMERA FAR FROM THE ORIGIN STILL ANSWERS ITS PIXEL: a CAD part can bake world coordinates that place
    // the camera ~1e18 from the origin. The pixel ray is unprojected through the projection in view space and only
    // then mapped to the world by the view's inverse; inverting projection * view failed the Hadamard test (and lost
    // the projection's depth term to the translation's rounding), so screenRay() answered nullopt and
    // screenToWorldRay() threw bad_optional_access on a wheel.
    auto        camera = vn::make_shared<Camera>();
    const Vec3d centre(1.0e18, 0.0, 0.0);
    camera->setPerspective(45.0, 1.0, 10000.0);
    camera->setAspect(1.5);
    camera->lookAt(centre + Vec3d(0.0, 0.0, 100.0), centre, Vec3d(0.0, 1.0, 0.0));

    const CameraSnapshot picture = CameraSnapshot::of(*camera);
    const std::optional<vn::geom::spatial::Rayd> ray = picture.screenRay(Vec2d(0.5, 0.5));
    ASSERT_TRUE(ray.has_value()) << "a valid perspective camera far from the origin still gives its pixel ray";
    const Vec3d expected = (camera->target() - camera->eye()).normalized();
    EXPECT_NEAR(ray->direction.x, expected.x, 1e-12);
    EXPECT_NEAR(ray->direction.y, expected.y, 1e-12);
    EXPECT_NEAR(ray->direction.z, expected.z, 1e-12);
    EXPECT_DOUBLE_EQ(ray->origin.x, camera->eye().x) << "a perspective ray starts at the eye";
    EXPECT_DOUBLE_EQ(ray->origin.y, camera->eye().y);
    EXPECT_DOUBLE_EQ(ray->origin.z, camera->eye().z);

    // The live camera's convenience call is that same ray and must not throw.
    const vn::geom::spatial::Rayd own = camera->screenToWorldRay(Vec2d(0.5, 0.5));
    EXPECT_DOUBLE_EQ(own.direction.x, ray->direction.x);
    EXPECT_DOUBLE_EQ(own.direction.y, ray->direction.y);
    EXPECT_DOUBLE_EQ(own.direction.z, ray->direction.z);

    // The same camera at the origin: a pixel's DIRECTION is a fact of the camera's orientation, not of where the world
    // origin sits, so both cameras must answer the same direction to machine precision (a world-point subtraction at
    // 1e18 loses about 1e-4 of it). Off-centre pixels exercise the view-space direction, not only the centre axis.
    auto twin = vn::make_shared<Camera>();
    twin->setPerspective(45.0, 1.0, 10000.0);
    twin->setAspect(1.5);
    twin->lookAt(Vec3d(0.0, 0.0, 100.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    const CameraSnapshot twin_picture = CameraSnapshot::of(*twin);
    for (const Vec2d screen01 : { Vec2d(0.5, 0.5), Vec2d(0.9, 0.1), Vec2d(0.1, 0.9) }) {
        const std::optional<vn::geom::spatial::Rayd> far_ray  = picture.screenRay(screen01);
        const std::optional<vn::geom::spatial::Rayd> twin_ray = twin_picture.screenRay(screen01);
        ASSERT_TRUE(far_ray.has_value());
        ASSERT_TRUE(twin_ray.has_value());
        EXPECT_NEAR(far_ray->direction.x, twin_ray->direction.x, 1e-12);
        EXPECT_NEAR(far_ray->direction.y, twin_ray->direction.y, 1e-12);
        EXPECT_NEAR(far_ray->direction.z, twin_ray->direction.z, 1e-12);
    }
}
TEST(CameraSnapshotTest, AnOrthographicPicturePicksWhatItShows)
{
    // a pick ray from the PRESENTED picture must reach the geometry the picture shows. The defect this
    // pins: the ray started at clip 0 - the MIDDLE of an orthographic depth range - so a model fitted at its own
    // distance sat BEHIND the ray's origin and every pick answered "nothing" on the default GUI path
    // (SurfaceWindow hands the answered frame's snapshot to the manipulator).
    //
    // AN OFF-CENTRE PIXEL, where the projection's near-plane crossing is clearly away from the eye; the centre case
    // is pinned beside it too because a geometric "is the eye on the ray" guess treated it differently even though the
    // orthographic origin rule is the same for every pixel.
    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    // The unit triangle spans +x/+y from its node's origin. Screen (0.2, 0.8) of this window is the view-space point
    // (-2.4, -1.8), so the offset puts the triangle's interior exactly under that pixel. Depth 10 from the eye is
    // inside the near HALF of the 0.1..100 range - where the middle-of-the-range origin cut the picture away.
    root->addChild(makeTriangleNode(Vec3d(-2.5, -1.9, -5.0), nullptr, u8"fitted"));

    auto camera = vn::make_shared<Camera>();
    camera->setOrthographic(-4.0, 4.0, -3.0, 3.0, 0.1, 100.0);
    camera->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));

    const CameraSnapshot                          picture = CameraSnapshot::of(*camera);
    const std::optional<vn::geom::spatial::Rayd> ray     = picture.screenRay(Vec2d(0.2, 0.8));
    ASSERT_TRUE(ray.has_value());
    EXPECT_NEAR(ray->origin.z, 5.0 - camera->nearPlane(), 1e-9) << "the ray starts at the near plane, not mid-range";
    const RayIntersectionResult hit = RayIntersection::intersectScene(*ray, scene.get());
    ASSERT_TRUE(hit.hit) << "the picture's pixel shows the triangle, so a pick through it must reach it";
    EXPECT_NEAR(hit.point.z, -5.0, 1e-9);
}

TEST(CameraSnapshotTest, APointerQueryAimsWithThePictureNotTheLiveCamera)
{
    // THE ONE PLACE THE ONE-FRAME LEAD IS A SEMANTIC ERROR (design N17): the camera moved on, the picture on screen has
    // not. A press must resolve against the pose the user is aiming at.
    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    // The unit triangle spans +x/+y from its node's origin, so an offset of -0.1 puts the picture's CENTRE ray
    // through its interior (a vertex is not a hit worth pinning a rule on).
    root->addChild(makeTriangleNode(Vec3d(-0.1, -0.1, -5), nullptr, u8"centre"));
    // A SECOND piece, far off that ray: it exists so the scene's bounding-box centre (the answer a MISS falls back to)
    // is NOT the point the picture's centre ray hits - which is what lets the two halves of this case differ.
    root->addChild(makeTriangleNode(Vec3d(3.0, 3.0, -5), nullptr, u8"corner"));

    auto camera = vn::make_shared<Camera>();
    camera->setPerspective(60.0, 0.1, 1000.0);
    camera->setAspect(1.0);
    camera->lookAt(Vec3d(0, 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    const CameraSnapshot picture = CameraSnapshot::of(*camera); // the frame the user can see

    auto manipulator = vn::make_shared<OrbitCameraManipulator>(camera.get(), scene.get());
    manipulator->onResize(vn::windowing::ResizeEvent{ /*width*/ 800, /*height*/ 800 });

    // The user keeps dragging: the LIVE camera now looks from somewhere else entirely, while the picture is still the
    // one above. (In the threaded engine that is one frame; here it is made large enough to be unmistakable.)
    camera->lookAt(Vec3d(0, 200, 0.001), Vec3d(0, 0, 0), Vec3d(0, 0, -1));

    // WHAT THE PICTURE SEES THROUGH ITS CENTRE: the triangle, from the pose above.
    const std::optional<vn::geom::spatial::Rayd> picture_ray = picture.screenRay(Vec2d(0.5, 0.5));
    ASSERT_TRUE(picture_ray.has_value());
    const Vec3d picture_origin(picture_ray->origin.x, picture_ray->origin.y, picture_ray->origin.z);
    const Vec3d picture_direction(picture_ray->direction.x, picture_ray->direction.y, picture_ray->direction.z);

    manipulator->setPresentedCamera(picture);
    // THE PICTURE'S CENTRE, in pixel indices: a pointer names a pixel and the ray goes through its centre, so the
    // centre of an 800-wide picture is at 399.5.
    ASSERT_TRUE(manipulator->setCenterFromScreen(399.5, 399.5)) << "the centre of that picture hits the triangle";
    const Vec3d anchored = camera->target();
    const Vec3d to_anchor(anchored.x - picture_origin.x, anchored.y - picture_origin.y, anchored.z - picture_origin.z);
    EXPECT_NEAR(to_anchor.cross(picture_direction).length(), 0.0, 1e-6)
        << "the anchor is ON the ray the user's picture sees through that pixel";
    EXPECT_NEAR(anchored.x, 0.0, 1e-6);
    EXPECT_NEAR(anchored.z, -5.0, 1e-6);

    // A DIFFERENT PICTURE GIVES A DIFFERENT ANSWER, on that picture's own ray: the query follows the frame the user is
    // looking at, which is the whole rule - not a fixed correction towards anything.
    auto elsewhere = vn::make_shared<Camera>();
    elsewhere->setPerspective(60.0, 0.1, 1000.0);
    elsewhere->setAspect(1.0);
    // A picture aimed at the OTHER piece (what the user sees after panning, say): its centre pixel lands on that piece,
    // so a press answering with it is both ON this picture's ray and far from the first answer.
    elsewhere->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(3.25, 3.25, -5.0), Vec3d(0.0, 1.0, 0.0));
    const CameraSnapshot                          side = CameraSnapshot::of(*elsewhere);
    const std::optional<vn::geom::spatial::Rayd> side_ray = side.screenRay(Vec2d(0.5, 0.5));
    ASSERT_TRUE(side_ray.has_value());
    const Vec3d side_origin(side_ray->origin.x, side_ray->origin.y, side_ray->origin.z);
    const Vec3d side_direction(side_ray->direction.x, side_ray->direction.y, side_ray->direction.z);

    manipulator->setPresentedCamera(side);
    (void)manipulator->setCenterFromScreen(399.5, 399.5);
    const Vec3d from_side = camera->target();
    const Vec3d to_side(from_side.x - side_origin.x, from_side.y - side_origin.y, from_side.z - side_origin.z);
    EXPECT_NEAR(to_side.cross(side_direction).length(), 0.0, 1e-6)
        << "the anchor is on the ray THIS picture sees through that pixel";
    EXPECT_GT((from_side - anchored).length(), 0.5)
        << "and a different picture is a different answer - the query follows what the user sees, not a correction";

    // Clearing it is the documented way back to the live camera (the default every other case in this suite uses).
    manipulator->clearPresentedCamera();
    EXPECT_FALSE(manipulator->presentedCamera().has_value());
}

TEST(RenderEngineTest, TheFramesPictureOutcomeIsAFactOfTheFrame)
{
    // WHAT BECAME OF THE PICTURE is a value about ONE frame (see PresentOutcome): a host acts on Lost (it re-attaches)
    // and must not read a device-wide counter to work out whether the frame it asked for reached the window. Skipped
    // is not a failure: it is a frame that named no target at all (a device that presents nothing, an offline bake).
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    EXPECT_EQ(engine->presentRecord().frame, 0U) << "no frame has been answered yet";
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->presentRecord().frame, engine->frameNumber()) << "the answer belongs to the frame that produced it";
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);

    // The surface could not take the next frame (the window went away under it): the frame is over and the picture is
    // lost - which is the one outcome a host has to act on.
    backend->surface_half.present_outcome = PresentOutcome::Lost;
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Lost);
    EXPECT_EQ(engine->presentRecord().frame, engine->frameNumber());

    // The chain stopped matching the surface (a resize landed between the frame's acquire and its present): the picture
    // did not reach it, but NOTHING IS LOST and the host owes no move - the engine forgets the size it announced, so the
    // NEXT frame re-announces it and the backend rebuilds (pinned by AnOutOfDateChainReAnnouncesTheSizeOnTheNextFrame).
    // That is the fact `Outdated` carries on its own; folded into `Lost` it read as "re-attach", which is why a healthy
    // resize used to look like a fault.
    backend->surface_half.present_outcome = PresentOutcome::Outdated;
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Outdated);
    backend->surface_half.present_outcome = PresentOutcome::Presented;
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);

    // And a frame that named NO target presents nowhere by design: Skipped, not Lost.
    backend->surface_half.present_outcome = PresentOutcome::Presented;
    auto windowless         = vn::make_shared<MockBackend>();
    windowless->has_surface = false;
    auto offline_engine     = vn::make_shared<RenderEngine>();
    offline_engine->setDevice(windowless);
    ASSERT_TRUE(offline_engine->initialize());
    PassDesc offline_pass_desc; // the same declaration, stated on the windowless engine
    offline_pass_desc.camera  = camera;
    offline_pass_desc.content = scene;
    (void)vn::test::applyPassForTest(offline_engine, std::move(offline_pass_desc), 0);
    ASSERT_TRUE(offline_engine->frame().ran());
    EXPECT_EQ(offline_engine->presentRecord().outcome, PresentOutcome::Skipped)
        << "a device that presents nothing is a first-class state, not a lost frame";
}

/**
 * @brief An out-of-date chain is repaired by the SAME announcement a lost picture uses - and by nobody else.
 *
 * The repair for `Outdated` is the repair for `Lost` (see RenderEngine::runEngineHalf): the engine forgets the size it
 * announced, so the next frame hands the same numbers again and the backend rebuilds the chain from them. Pinned on its
 * own because the fact it protects is "a host owes no move": a host that read `Outdated` as `Lost` would re-attach for
 * a surface that never moved, which is exactly what folding the two answers together used to cause.
 */
TEST(RenderEngineTest, AnOutOfDateChainReAnnouncesTheSizeOnTheNextFrame)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    auto area = engine->createArea(engine);
    area->resize(800, 600);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    ASSERT_TRUE(engine->frame().ran());
    ASSERT_EQ(backend->surface_half.resize_calls, 1) << "the frame's own head announces the size it is laid out on";

    // The surface moved under the frame that was already holding its image.
    backend->surface_half.present_outcome = PresentOutcome::Outdated;
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Outdated);

    // The next frame re-announces the same numbers (that IS the rebuild), and the picture lands.
    backend->surface_half.present_outcome = PresentOutcome::Presented;
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(backend->surface_half.resize_calls, 2)
        << "an out-of-date chain is repaired by re-announcing the size the next frame is built on";
    EXPECT_EQ(backend->surface_half.last_surface_width, 800);
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);
}

/**
 * @brief A backend whose frame body throws, to pin "a frame is answered even then" (see RenderEngine::frame).
 */
class ThrowingFrameBackend : public MockBackend {
  public:
    PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
    {
        (void)frame;
        (void)present_to;
        throw std::runtime_error("synthetic frame failure");
    }
};

TEST(RenderEngineTest, AThrowingEngineHalfIsAnsweredInsteadOfKillingTheThread)
{
    // The engine half calls into the backend, so a backend bug used to leave the frame unanswered:
    // inline the exception reached the host mid-frame(), and on a frame thread it left the thread function - which is
    // `std::terminate`, i.e. one frame took the whole process down. A frame is a value and is ALWAYS answered (design
    // 2.12), so the throw becomes a Failed outcome plus one coded report in both modes.
    auto backend = vn::make_shared<ThrowingFrameBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    // Inline: the frame is answered and the host is TOLD, instead of being handed an exception out of frame().
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Failed);
    EXPECT_EQ(engine->presentRecord().frame, engine->frameNumber());
    EXPECT_EQ(engine->frameResult().present, PresentOutcome::Failed) << "the whole answer says the same thing";
    // The report is about the FRAME, whatever else this plan had to say about its own wiring.
    const auto failureReport = [](const std::vector<RenderDiagnostic>& diagnostics) -> const RenderDiagnostic* {
        for (const RenderDiagnostic& diagnostic : diagnostics) {
            if (diagnostic.code == u8"engine.frame.failed") {
                return &diagnostic;
            }
        }
        return nullptr;
    };
    const RenderDiagnostic* const reported_failure = failureReport(reported);
    ASSERT_NE(reported_failure, nullptr) << "the throw is reported, not swallowed";
    EXPECT_EQ(reported_failure->severity, DiagnosticSeverity::Error) << "the frame drew nothing: this is not a warning";
    EXPECT_EQ(reported_failure->message.as_std_str().find("synthetic frame failure") != std::string::npos, true)
        << "the sentence says what threw";

    // On the frame thread the same throw used to escape the thread function; the completion a host waits on is now
    // exactly what it was always meant to be - a frame that finished, not one that vanished.
    engine->setFrameThreading(FrameThreading::EngineThread);
    reported.clear();
    ASSERT_TRUE(engine->frame().submitted());
    EXPECT_TRUE(engine->waitForFrame(std::chrono::milliseconds(5000))) << "the frame is answered, so the wait returns";
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Failed);
    EXPECT_EQ(engine->frameResult().present, PresentOutcome::Failed);
    EXPECT_NE(failureReport(reported), nullptr) << "the threaded frame reported the same failure";
}

namespace
{

/**
 * @brief Something whose DEATH is observable: the sink closure that captures it is owned by the engine's diagnostics
 *        route, so the last copy goes away with the engine (`G11`: the test waits on the fact, not on a sleep).
 */
struct EngineDeath {
    std::promise<void> promise;

    ~EngineDeath()
    {
        promise.set_value();
    }
};

/**
 * @brief A device that reports while the engine releases its frame driver in the destructor: the destructor has
 *        detached the route and silenced the sink, so the report must not reach the host's callback.
 */
class ReportingShutdownBackend : public MockBackend {
  public:
    void releaseFrameDriver(RenderFrameExecutor& session) override
    {
        emitDiagnostic(DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest, u8"the driver went away");
        MockBackend::releaseFrameDriver(session);
    }
};

} // namespace

/**
 * @brief A refusal report runs after the phase gate is released, so a sink may ask for another pass-table change.
 */
TEST(RenderEngineTest, APlanRefusalSinkMayApplyAPassTableChangeWithoutDeadlocking)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto once   = std::make_shared<std::atomic<bool>>(false);
    auto done   = std::make_shared<std::promise<void>>();
    std::future<void> finished = done->get_future();
    const vn::wptr<RenderEngine> weak = engine;
    engine->setDiagnosticSink([weak, once, done](const RenderDiagnostic& diagnostic) {
        if (diagnostic.code != String(u8"engine.compile.plan_refused") || once->exchange(true)) {
            return;
        }
        bool applied = false;
        if (const sptr<RenderEngine> locked = weak.lock()) {
            applied = locked->applyPlan(Plan{}).applied();
        }
        once->store(applied, std::memory_order_release);
        done->set_value();
    });

    auto       invalid = std::make_shared<Plan>();
    invalid->passes.push_back(PassDesc{}); // an unnamed pass: validation refuses the plan
    std::thread worker([engine, invalid]() { (void)engine->applyPlan(*invalid); });
    const auto status = finished.wait_for(std::chrono::seconds(5));
    if (status == std::future_status::ready) {
        worker.join();
    }
    else {
        worker.detach();
    }
    ASSERT_EQ(status, std::future_status::ready) << "the refusal sink re-entered applyPlan without deadlocking on the phase gate";
    EXPECT_TRUE(once->load(std::memory_order_acquire)) << "the inner valid plan applied while the outer refusal was being reported";
}

TEST(RenderEngineTest, ADiagnosticSinkMayDestroyAnotherEngineSharingTheDevice)
{
    auto backend = vn::make_shared<MockBackend>();
    auto first   = vn::make_shared<RenderEngine>();
    auto second  = std::make_shared<sptr<RenderEngine>>(vn::make_shared<RenderEngine>());
    first->setDevice(backend);
    (*second)->setDevice(backend);

    auto              death     = std::make_shared<EngineDeath>();
    std::future<void> torn_down = death->promise.get_future();
    (*second)->setDiagnosticSink([death](const RenderDiagnostic&) {});
    death.reset();

    int first_reports = 0;
    first->setDiagnosticSink([&first_reports, second](const RenderDiagnostic&) {
        ++first_reports;
        second->reset();
    });

    backend->emitDiagnostic(DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest, u8"shared device report");
    EXPECT_EQ(torn_down.wait_for(std::chrono::seconds(5)), std::future_status::ready)
        << "the second engine was torn down during the report without invalidating the route walk";
    EXPECT_GE(first_reports, 1) << "the first engine's sink still saw the report";
    EXPECT_EQ(second->get(), nullptr);
}

TEST(RenderEngineTest, AnEngineDestructorDoesNotDeliverDeviceReportsToTheSink)
{
    auto backend = vn::make_shared<ReportingShutdownBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    int reported = 0;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic&) { ++reported; });
    engine.reset();

    EXPECT_EQ(reported, 0) << "the destructor detached the route and silenced the sink before releasing the device";
}
TEST(RenderEngineTest, AThrowingSinkStillLeavesTheFrameAnswered)
{
    // THE INVARIANT MUST NOT DEPEND ON HOST CODE. A diagnostic is counted, then handed to the host's sink - and the
    // sink is host code. Before the route swallowed a throw, an exception out of it travelled back through whichever
    // frame path reported: the answer was never published, so every `waitForFrame(N)` for that frame sat out its
    // timeout - the one thing "a frame is always answered" exists to forbid. The count is taken first, so the report
    // survives the throw even though the host's observation of it does not.
    auto backend = vn::make_shared<ThrowingFrameBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    engine->setDiagnosticSink([](const RenderDiagnostic&) { throw std::runtime_error("a sink that throws"); });

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish(); // so the only report the sink sees is the frame's own failure

    // The frame still runs: the exception belongs to the sink, not to the frame.
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->presentRecord().frame, engine->frameNumber()) << "the answer was published anyway";
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Failed) << "the engine half threw, so nothing was drawn";
    EXPECT_EQ(engine->frameResult().present, PresentOutcome::Failed);
    EXPECT_TRUE(engine->waitForFrame(engine->frameNumber())) << "a host waiting for this frame is answered, not timed out";
    EXPECT_EQ(engine->diagnosticCount(), 1u) << "the report is counted before the sink is called, so the throw cannot hide it";

    // The threaded position answers the same way: the sink's throw never escapes the frame thread.
    engine->setFrameThreading(FrameThreading::EngineThread);
    ASSERT_TRUE(engine->frame().submitted());
    const std::uint64_t number = engine->frameNumber();
    EXPECT_TRUE(engine->waitForFrame(number, std::chrono::milliseconds(5000))) << "the threaded frame is answered too";
    EXPECT_EQ(engine->presentRecord().frame, number);
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Failed);
}

TEST(RenderEngineTest, AFrameThreadedEngineAnswersTheSamePictureAndSaysWhenItLanded)
{
    // THE ENGINE THREAD IS A PLACE, NOT A DIFFERENT PICTURE (design 2.12). frame() builds the content half and hands
    // the engine half over, so it RETURNS BEFORE the frame is on screen - the outcome says so (Submitted), the picture
    // follows one frame later, and waitForFrame is the one explicit "is it there yet".
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish(); // the host's verb (see Scene::publish)

    // The reference: the inline path, which is what every other case in this file measures.
    ASSERT_TRUE(engine->frame().ran());
    const std::uint64_t inline_frame = engine->frameNumber();
    ASSERT_EQ(inline_frame, 1U) << "a frame's id is its place in this engine's sequence";
    EXPECT_TRUE(engine->waitForFrame(inline_frame)) << "inline, every built frame is already answered";
    const auto& inline_commands = engine->frameDescription().passes.at(0).draw->packets.at(0).commands;
    ASSERT_NE(inline_commands, nullptr);
    ASSERT_EQ(inline_commands->size(), 1U);

    // Now the same frame with a thread behind it.
    engine->setFrameThreading(FrameThreading::EngineThread);
    EXPECT_EQ(engine->frameThreading(), FrameThreading::EngineThread);
    EXPECT_TRUE(engine->frame().submitted()) << "the caller does not wait for the device";
    const std::uint64_t threaded_frame = engine->frameNumber();
    ASSERT_EQ(threaded_frame, 2U);
    EXPECT_TRUE(engine->waitForFrame(threaded_frame)) << "waitForFrame is how a host asks for it";
    EXPECT_TRUE(engine->waitForFrame()) << "the same wait without a number: the last frame built";

    // THE SAME PICTURE, one thread away: the very same geometry at the very same world position.
    const auto& threaded_commands = engine->frameDescription().passes.at(0).draw->packets.at(0).commands;
    ASSERT_NE(threaded_commands, nullptr);
    ASSERT_EQ(threaded_commands->size(), 1U);
    EXPECT_EQ(threaded_commands->at(0).geometry.get(), inline_commands->at(0).geometry.get());
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            EXPECT_DOUBLE_EQ(threaded_commands->at(0).model_matrix(row, column),
                             inline_commands->at(0).model_matrix(row, column));
        }
    }

    // A frame that cannot be on screen yet says so instead of blocking for its timeout's worth of frames.
    EXPECT_FALSE(engine->waitForFrame(threaded_frame + 100, std::chrono::milliseconds(1)))
        << "a number this engine never built is not 'answered later'";
    EXPECT_FALSE(engine->waitForFrame(0)) << "no frame was ever built under that id";

    // MANY FRAMES, WITH CONTENT CHANGING UNDER THEM: this is the arrangement the whole design exists for - the content
    // half publishes a frame's writes while the engine half is still answering the one before it. Nothing here may
    // crash, and every frame must still reach the device exactly once.
    int added = 0;
    for (int step = 0; step < 8; ++step) {
        root->addChild(makeTriangleNode(Vec3d(0.5, 0.0, -3.0 - 0.1 * step), nullptr, u8"step"));
        ++added;
        (void)scene->publish(); // the content half publishes while the engine half answers the previous frame
        EXPECT_TRUE(engine->frame().submitted());
        EXPECT_TRUE(engine->waitForFrame()) << "frame " << engine->frameNumber();
        const auto& commands = engine->frameDescription().passes.at(0).draw->packets.at(0).commands;
        ASSERT_NE(commands, nullptr);
        EXPECT_EQ(commands->size(), static_cast<std::size_t>(1 + added)) << "step " << step;
    }

    // Back to inline: the next frame is answered before frame() returns, and the thread is joined.
    engine->setFrameThreading(FrameThreading::Inline);
    EXPECT_TRUE(engine->frame().ran());
    EXPECT_TRUE(engine->waitForFrame());
    EXPECT_EQ(backend->frames_executed, 11) << "every frame reached the device exactly once, whichever thread drove it";
}

/**
 * @brief A backend that stops INSIDE a frame until the test lets it go.
 *
 * @details
 * - The only way to make "a frame is being recorded" a deterministic fact: every question about what may happen while
 *   the engine thread is busy needs a frame that cannot finish on its own.
 */
class GatedBackend : public MockBackend {
  public:
    /**
     * @brief Arms the gate: from now on a frame stops inside executeFrame until release().
     *
     * @details
     * - ARMED EXPLICITLY, because a frame is not always somebody else's: an inline frame IS the caller's own call, so a
     *   gate that is always on would block the very thread that would release it.
     */
    void arm()
    {
        const std::lock_guard<std::mutex> lock(gate);
        armed    = true;
        released = false;
        entered  = false;
    }

    PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
    {
        {
            std::unique_lock<std::mutex> lock(gate);
            if (!armed) {
                return MockBackend::executeFrame(frame, present_to);
            }
            entered = true;
            changed.notify_all();
            changed.wait(lock, [this] { return released; });
        }
        return MockBackend::executeFrame(frame, present_to);
    }

    void waitEntered()
    {
        std::unique_lock<std::mutex> lock(gate);
        changed.wait(lock, [this] { return entered; });
    }

    void release()
    {
        const std::lock_guard<std::mutex> lock(gate);
        released = true;
        changed.notify_all();
    }

  private:
    std::mutex              gate;
    std::condition_variable changed;
    bool                    armed{ false };
    bool                    entered{ false };
    bool                    released{ false };
};

/*
 * @brief The host releases its last owning handle while a submitted frame is in flight: the destructor waits for
 *        the frame to finish and joins the engine thread, so the root may be released on any host thread.
 *
 * This is the legal half of the async lifetime rule (`graphics-threading.md` 2.21): a frame half never owns the
 * engine, and the destructor is the one place an in-flight engine half is joined.
 */
TEST(RenderEngineTest, AnEngineReleasedOnAHostThreadWaitsForASubmittedFrameAndJoins)
{
    auto backend = vn::make_shared<GatedBackend>();
    auto holder  = std::make_shared<sptr<RenderEngine>>(vn::make_shared<RenderEngine>());
    (*holder)->setDevice(backend);
    ASSERT_TRUE((*holder)->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(*holder, std::move(pass_desc), 0);
    (void)scene->publish();

    ASSERT_TRUE((*holder)->setFrameThreading(FrameThreading::EngineThread).applied());
    backend->arm();
    ASSERT_TRUE((*holder)->frame().submitted());
    backend->waitEntered();

    auto              torn_down = std::make_shared<std::promise<void>>();
    std::future<void> done      = torn_down->get_future();
    std::thread release([holder, torn_down]() mutable {
        holder->reset();
        torn_down->set_value();
    });
    const auto early = done.wait_for(std::chrono::milliseconds(50));
    backend->release();
    const auto finished = done.wait_for(std::chrono::seconds(5));
    release.join();

    EXPECT_EQ(early, std::future_status::timeout)
        << "the destructor waits for the submitted frame to finish before it joins the engine thread";
    EXPECT_EQ(finished, std::future_status::ready) << "the released root joins its frame thread and dies";
    EXPECT_EQ(holder->get(), nullptr);
}

TEST(RenderEngineTest, AFrameThreadedEnginesPassCostIsWholeOnceTheFrameIsAnswered)
{
    // THE COST IS A FACT OF THE FRAME AND TRAVELS WITH ITS ANSWER (design 2.12,
    // ADR-2026-11-26-a-pass-cost-belongs-to-the-frame): the content half measures its describe share, the engine half its
    // expansion, and both land on the frame value - so the number a host reads is the ANSWERED frame's, whole, and a
    // frame that has only been handed over publishes nothing. The gate makes "the frame is in flight" a fact instead of
    // a race: the engine half stops inside executeFrame, which is after its expansion was measured.
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    // Enough content that describing AND expanding it is measurable at all: a 0 would let the assertions below pass for
    // the wrong reason.
    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    for (int index = 0; index < 2000; ++index) {
        root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr));
    }
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish();

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered();

    // NOTHING HAS BEEN ANSWERED: the table has no number to report for this pass, and says so rather than reporting
    // the half of the cost the content half already knows.
    const FrameTable building = engine->frameTable();
    ASSERT_EQ(building.passes.size(), 1u);
    EXPECT_EQ(building.passes[0].record_micros, 0u) << "an unanswered frame has cost a host nothing it can read";

    backend->release();
    ASSERT_TRUE(engine->waitForFrame(std::chrono::milliseconds(5000)));
    const FrameTable answered = engine->frameTable();
    ASSERT_EQ(answered.passes.size(), 1u);
    EXPECT_GT(answered.passes[0].record_micros, 0u) << "the answered frame's cost is whole: the expansion is part of it";

    // THE NEXT FRAME IS IN FLIGHT AND NOT ANSWERED: it publishes nothing, so the table keeps saying what the answered
    // frame cost (a frame folded in as it is built would show a mixture of two frames here).
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered();
    const FrameTable in_flight = engine->frameTable();
    ASSERT_EQ(in_flight.passes.size(), 1u);
    EXPECT_EQ(in_flight.passes[0].record_micros, answered.passes[0].record_micros) << "a frame that has not been answered does not rewrite the numbers";

    backend->release();
    ASSERT_TRUE(engine->waitForFrame(std::chrono::milliseconds(5000)));
    engine->setFrameThreading(FrameThreading::Inline);
}

TEST(RenderEngineTest, PreparingAFrameDoesNotRewriteTheLastFramesNumbers)
{
    // A PREPARE IS NOT A FRAME (see RenderEngine::prepare): it compiles the value the next frame() would build so a host
    // can gate a load on it, and it measures that rehearsal - but the numbers a host reads describe a frame that RAN, so
    // the last answered frame's cost must survive it untouched.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    for (int index = 0; index < 2000; ++index) {
        root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr));
    }
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish();

    engine->setFrameThreading(FrameThreading::EngineThread);
    ASSERT_TRUE(engine->frame().submitted());
    ASSERT_TRUE(engine->waitForFrame(std::chrono::milliseconds(5000)));
    const FrameTable answered = engine->frameTable();
    ASSERT_EQ(answered.passes.size(), 1u);
    ASSERT_GT(answered.passes[0].record_micros, 0u);

    const PrepareReport warmed = engine->prepare();
    // The outcome is the BACKEND's answer (a test double keeps nothing compiled, so it says Unsupported); what this case
    // is about is that the call ran and changed nothing a host reads as a frame's cost.
    EXPECT_NE(warmed.status, PrepareReport::Status::NotReady) << "the engine is ready, so the rehearsal ran";

    const FrameTable afterwards = engine->frameTable();
    ASSERT_EQ(afterwards.passes.size(), 1u);
    EXPECT_EQ(afterwards.passes[0].record_micros, answered.passes[0].record_micros) << "the table reports frames that ran, not the one a prepare rehearsed";
    engine->setFrameThreading(FrameThreading::Inline);
}

TEST(RenderEngineTest, APassAnswersItsOwnCostNotTheOneThatLeftItsSlot)
{
    // THE COST IS JOINED BY PASS IDENTITY (ADR-2026-11-26-a-pass-cost-belongs-to-the-frame): the answered frame's numbers
    // name the passes they were measured for. A pass that did not run in that frame therefore answers 0 even when it now
    // occupies the slot the measured pass used to occupy - a positional join would hand it a neighbour's number.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    for (int index = 0; index < 2000; ++index) {
        root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr));
    }
    (void)scene->publish();
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    // One pass that runs and costs something measurable, one that is registered but disabled - so the frame measured a
    // number for the first and provably none for the second.
    PassDesc busy_desc;
    busy_desc.name    = u8"busy";
    busy_desc.camera  = camera;
    busy_desc.content = scene;
    PassDesc idle_desc;
    idle_desc.name    = u8"idle";
    idle_desc.camera  = camera;
    idle_desc.enabled = false;
    (void)vn::test::applyPassForTest(engine, busy_desc, 0);
    (void)vn::test::applyPassForTest(engine, idle_desc, 10);

    ASSERT_TRUE(engine->frame().ran());
    const FrameTable measured = engine->frameTable();
    ASSERT_EQ(measured.passes.size(), 2u);
    ASSERT_EQ(measured.passes[0].name, u8"busy");
    ASSERT_GT(measured.passes[0].record_micros, 0u) << "the pass that ran was measured";
    ASSERT_EQ(measured.passes[1].record_micros, 0u) << "the disabled pass was not";

    // THE MEASURED PASS LEAVES: "idle" is the only row left, in the position "busy" held when it was measured.
    Plan only_idle;
    only_idle.passes.push_back(idle_desc);
    ASSERT_TRUE(engine->applyPlan(only_idle).applied());

    const FrameTable after = engine->frameTable();
    ASSERT_EQ(after.passes.size(), 1u);
    EXPECT_EQ(after.passes[0].name, u8"idle");
    EXPECT_EQ(after.passes[0].record_micros, 0u) << "the number belonged to the pass that ran; its successor inherits nothing";
}

TEST(RenderEngineTest, ASessionsShapeIsEditedBetweenFramesNotDuringOne)
{
    // A SESSION'S SHAPE BELONGS TO NO FRAME (design 2.12): the pass list, the resources table and the backend's retained
    // state are what the engine thread walks while it records, so a change that lands during a frame is refused - once
    // per episode, with a diagnostic that names the call - instead of editing a list something is already reading.
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(pass_desc), 0), nullptr);
    const std::size_t passes_before = engine->passCount();

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the engine thread is now INSIDE the frame

    const std::size_t diagnostics_before = engine->diagnosticCount();
    PassDesc          extra_desc;
    extra_desc.camera = camera;
    EXPECT_EQ(vn::test::applyPassForTest(engine, extra_desc, 1), nullptr) << "refused while a frame is being recorded";
    vn::test::clearPassesForTest(engine);
    EXPECT_EQ(engine->passCount(), passes_before) << "and the session keeps the shape the frame is drawing";
    EXPECT_EQ(engine->diagnosticCount(), diagnostics_before + 1U)
        << "one report for the episode, not one per call: the host hears it once";

    EXPECT_EQ(vn::test::applyPassForTest(engine, extra_desc, 1), nullptr) << "still refused";
    EXPECT_EQ(engine->diagnosticCount(), diagnostics_before + 1U) << "and still one report";

    backend->release();
    EXPECT_TRUE(engine->waitForFrame());
    const auto extra = vn::test::applyPassForTest(engine, std::move(extra_desc), 1);
    ASSERT_NE(extra, nullptr) << "between frames the same call is nothing special";
    EXPECT_EQ(engine->passCount(), passes_before + 1U);
    EXPECT_EQ(engine->diagnosticCount(), diagnostics_before + 1U) << "an accepted change says nothing at all";

    engine->setFrameThreading(FrameThreading::Inline);
    vn::test::removePassForTest(engine, extra.get());
    engine->shutdown();
}

TEST(RenderEngineTest, SwappingTheDeviceWaitsForTheFrameInFlight)
{
    // `setDevice` gives the OLD frame driver back and replaces `session_`, while the engine thread may
    // be inside `session_->executeFrame`. Every other session change already obeys the rule (`applyPlan` refuses while
    // busy, `setFrameThreading` refuses while the interval is held, `shutdown` waits for the pump); this pins the one
    // lifecycle swap that returns the object a frame is running through.
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(pass_desc), 0), nullptr);
    (void)scene->publish();

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the engine thread is INSIDE the frame, running through the driver this swap gives back

    auto              later    = vn::make_shared<MockBackend>();
    std::atomic<bool> returned{ false };
    std::thread       swapper([&engine, &later, &returned]() {
        engine->setDevice(later);
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(returned.load()) << "the swap waits for the frame the old driver was running";
    EXPECT_EQ(engine->device(), backend.get()) << "and the old device stays this engine's while that frame runs";

    backend->release();
    swapper.join();
    EXPECT_TRUE(returned.load());
    EXPECT_EQ(engine->device(), later.get()) << "then the new device is in place";
}

TEST(RenderEngineTest, ADeviceSwapFromInsideTheFrameIntervalChangesNothingAndSaysSoOnce)
{
    // A device swap cannot wait for the frame it is called from: in an inline frame the calling thread holds the
    // interval, so waiting would wait for itself. It refuses as a value-less verb with one report per episode and
    // leaves the old device attached; the same call works between frames.
    auto first  = vn::make_shared<MockBackend>();
    auto second = vn::make_shared<MockBackend>();
    auto engine = vn::make_shared<RenderEngine>();
    engine->setDevice(first);
    ASSERT_TRUE(engine->initialize());

    auto unpublished = vn::make_shared<Scene>(); // never published, so the compile reports from inside the frame
    auto camera      = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.name    = u8"main";
    pass_desc.camera  = camera;
    pass_desc.content = unpublished;
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(pass_desc), 0), nullptr);

    std::vector<RenderDiagnostic> received;
    bool                          swapped_inside = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic& diagnostic) {
        received.push_back(diagnostic);
        if (!swapped_inside && diagnostic.code == String(u8"engine.compile.unpublished_scene")) {
            swapped_inside = true;
            engine->setDevice(second);
        }
    });

    const FrameCallOutcome outcome = engine->frame();
    EXPECT_TRUE(outcome.ran());
    ASSERT_TRUE(swapped_inside) << "the case rests on the compile reporting from inside its own frame";
    EXPECT_EQ(engine->device(), first.get()) << "the refused swap left the old device attached";
    EXPECT_EQ(first->sessions_released, 0);
    EXPECT_EQ(second->sessions_created, 0);
    bool refusal_reported = false;
    for (const RenderDiagnostic& diagnostic : received) {
        if (diagnostic.code == String(u8"engine.device.refused_from_frame")) {
            refusal_reported = true;
        }
    }
    EXPECT_TRUE(refusal_reported) << "the refusal is a named report, once per episode";

    // Between frames the same swap is accepted.
    engine->setDevice(second);
    EXPECT_EQ(engine->device(), second.get());
    EXPECT_EQ(first->sessions_released, 1);
    EXPECT_EQ(second->sessions_created, 1);
}

TEST(RenderEngineTest, ADeviceSwapWaitsForTheContentHalfOfAFrameBeingBuilt)
{
    // The old swap waited only for the engine thread; the content half compiles under the same session guard and is
    // the other obligation of a device change. Another host thread's swap therefore waits for it too - and keeps the
    // interval so no new frame starts between the wait and the swap.
    auto first  = vn::make_shared<MockBackend>();
    auto second = vn::make_shared<MockBackend>();
    auto engine = vn::make_shared<RenderEngine>();
    engine->setDevice(first);
    ASSERT_TRUE(engine->initialize());

    auto unpublished = vn::make_shared<Scene>();
    auto camera      = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.name    = u8"main";
    pass_desc.camera  = camera;
    pass_desc.content = unpublished;
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(pass_desc), 0), nullptr);

    std::mutex              gate;
    std::condition_variable changed;
    bool                    entered = false;
    bool                    release = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic& diagnostic) {
        if (diagnostic.code != String(u8"engine.compile.unpublished_scene")) {
            return;
        }
        std::unique_lock<std::mutex> lock(gate);
        entered = true;
        changed.notify_all();
        changed.wait(lock, [&] { return release; });
    });

    std::thread builder([engine] { (void)engine->frame(); });
    {
        std::unique_lock<std::mutex> lock(gate);
        changed.wait(lock, [&] { return entered; });
    }

    std::atomic<bool> returned{ false };
    std::thread       swapper([&engine, &second, &returned] {
        engine->setDevice(second);
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(returned.load()) << "the swap waits for the content half still compiling against the old session";

    {
        const std::lock_guard<std::mutex> lock(gate);
        release = true;
    }
    changed.notify_all();
    builder.join();
    swapper.join();

    EXPECT_TRUE(returned.load());
    EXPECT_EQ(engine->device(), second.get());
    EXPECT_EQ(first->sessions_released, 1);
    EXPECT_EQ(second->sessions_created, 1);
}

TEST(RenderEngineTest, AViewResizeWaitsForTheFrameBeforeItRestatesItsChain)
{
    // THE VIEW'S SIZE IS A SESSION CHANGE TOO. Resizing a chain restates the passes it re-lays out (PassChain::resize
    // -> restate -> commit), and a chain commit waits for the frame in flight (PlanWait::Wait) - the wait the next
    // frame takes in FramePump::beginFrame, with no timeout to miss. Two facts come out of it - the HUD keeps up with
    // the window, and the log has no refusal in it, because a resize is not a mistake. (Found by a demo run that
    // resized while a frame was being recorded: the surface went Pending at shutdown and the layout step was refused.)
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto view = vn::make_shared<SceneView>();
    view->setEngine(engine);
    BuiltinPipelineDesc request;
    request.camera              = view->camera();
    request.content             = view->scene();
    request.gizmo.source_camera = view->camera(); // the overlay whose box the resize re-lays out
    sptr<PassChain> pipeline = BuiltinPipeline::build(engine, request, view->passScope());
    ASSERT_NE(pipeline, nullptr);
    view->setChain(pipeline);
    view->resize(320, 240, 1.0); // the first layout: nothing is in flight, so the box is laid out

    const sptr<RenderPass> gizmo = pipeline->passByRole(String(BuiltinPipeline::kGizmoRole));
    ASSERT_NE(gizmo, nullptr);
    const std::optional<Viewport> laid_out = gizmo->declaration().viewport;
    ASSERT_TRUE(laid_out.has_value());

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the engine thread is inside a frame from here on

    const std::size_t diagnostics_before = engine->diagnosticCount();
    const auto        started            = std::chrono::steady_clock::now();
    std::thread       release([backend] {
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        backend->release(); // the frame the resize is waiting for
    });
    view->resize(640, 480, 1.0);
    release.join();
    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();

    EXPECT_EQ(engine->diagnosticCount(), diagnostics_before) << "a resize between frames is nothing to report";
    EXPECT_GE(waited, 40) << "the step waited for the frame it would have changed (the gate held it for 60 ms)";
    ASSERT_TRUE(gizmo->declaration().viewport.has_value());
    EXPECT_NE(gizmo->declaration().viewport->y, laid_out->y) << "the resize waited, then the chain was re-laid out";

    ASSERT_TRUE(engine->waitForFrame());
    engine->setFrameThreading(FrameThreading::Inline);
    engine->shutdown();
}

TEST(SceneViewTest, ASetSceneDuringAFrameWaitsForItAndRebinds)
{
    // A SCENE SWAP IS A CHAIN COMMIT TOO, so a frame being answered waits instead of refusing it: opening a document
    // (setScene) while the previous heavy frame is still on the engine thread must not drop the swap or report the
    // host's protocol violation. The wait has no timeout, so a multi-second frame cannot lose it either.
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto view = vn::make_shared<SceneView>();
    view->setEngine(engine);
    auto pipeline = buildFor(*view, engine);
    ASSERT_NE(pipeline, nullptr);

    auto replacement = vn::make_shared<Scene>();
    replacement->setRoot(vn::make_shared<Group>());

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the engine thread is inside a frame from here on

    const std::size_t diagnostics_before = engine->diagnosticCount();
    std::optional<SceneBindOutcome> outcome;
    std::atomic<bool>               returned{ false };
    std::thread       rebinder([&] {
        outcome = view->setScene(replacement);
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    EXPECT_FALSE(returned.load()) << "the rebind waits for the frame in flight instead of refusing the scene swap";

    backend->release();
    rebinder.join();
    EXPECT_TRUE(returned.load());
    ASSERT_TRUE(outcome.has_value());
    EXPECT_TRUE(outcome->bound()) << "the scene swap landed between frames";
    EXPECT_EQ(view->scene().get(), replacement.get());
    EXPECT_TRUE(pipeline->draws(replacement));
    EXPECT_EQ(engine->diagnosticCount(), diagnostics_before) << "a scene swap that waited is nothing to report";

    engine->setFrameThreading(FrameThreading::Inline);
    engine->shutdown();
}

TEST(RenderEngineTest, WaitingBetweenFramesWaitsForTheAnswerInFlight)
{
    // THE UNBOUNDED WAIT FOR A LIFECYCLE CHANGE (SurfaceWindow::init's attach, a session's first picture): it answers
    // once no frame is being built or answered, and it does not answer early for having waited long enough - a slow
    // frame is still a frame the change must not land in.
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish();

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the answer is in flight and cannot finish on its own

    std::atomic<bool> returned{ false };
    std::thread       waiter([&] {
        engine->waitBetweenFrames();
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    EXPECT_FALSE(returned.load()) << "the wait has no timeout: a frame in flight is waited out, not outlasted";

    backend->release();
    waiter.join();
    EXPECT_TRUE(returned.load());
    engine->setFrameThreading(FrameThreading::Inline);
}

TEST(RenderEngineTest, AMaterialEditLandsOnTheNextFrameEvenWhileTheEngineThreadRecords){
    // THE VALUE PATH UNDER REAL CONCURRENCY (design C19): the content side moves a material's values while the engine
    // thread is INSIDE a frame. Two facts have to hold at once - the frame in flight draws the values it was published
    // with (a mid-frame edit must not be half-drawn), and the next frame draws the new ones (an edit is never lost).
    // Both are read on the caller's thread AFTER the frame is answered, so the assertions share nothing with the engine
    // thread; what an edit crossing a recording thread would actually break is what scripts/tsan_check.sh watches.
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), material, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(pass_desc), 0), nullptr);
    (void)scene->publish(); // the host's verb (see Scene::publish)

    // The values the last answered frame drew, read through the command (which is what a backend reads).
    const auto red_of = [&engine]() -> float {
        const auto& commands = engine->frameDescription().passes.at(0).draw->packets.at(0).commands;
        if (commands == nullptr || commands->empty()) {
            return -1.0F;
        }
        const auto values = commands->front().materialDescription();
        return values != nullptr ? values->values().base_color.r : -1.0F;
    };

    ASSERT_TRUE(engine->frame().ran());
    ASSERT_TRUE(engine->waitForFrame());
    ASSERT_FLOAT_EQ(red_of(), 1.0F) << "the frame draws the values the material holds";

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the engine thread is now recording a frame

    material->setBaseColor(Colorf(0.0F, 1.0F, 0.0F, 1.0F)); // edited on the content thread, mid-frame
    (void)scene->publish();                                  // and published there: the frame in flight already
                                                             // took its picture, the next one takes this value

    backend->release();
    ASSERT_TRUE(engine->waitForFrame());
    EXPECT_FLOAT_EQ(red_of(), 1.0F) << "the frame that was in flight keeps the values it was published with";

    ASSERT_TRUE(engine->frame().submitted());
    ASSERT_TRUE(engine->waitForFrame());
    EXPECT_FLOAT_EQ(red_of(), 0.0F) << "and the next frame draws the edit: nothing is lost across the thread";

    engine->setFrameThreading(FrameThreading::Inline);
    engine->shutdown();
}

TEST(RenderEngineTest, AFrameUpdateRunsAtFrameStartOnTheContentThreadAndItsEditReachesThatFrame)
{
    // THE FRAME-START UPDATE POINT (RenderEngine::addFrameUpdate): a callback runs on the caller/content thread after the
    // interval is claimed and the previous frame is answered, before this frame is compiled; what it edits and
    // publishes belongs to THIS frame. The callback is the place a host delegates updates queued by other threads:
    // scene content and byte buffers are never mutated from those threads.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto positions = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0F, 0.0F, 0.5F, 1.0F, 0.0F, 0.5F, 0.0F, 1.0F, 0.5F });
    auto geometry  = vn::make_shared<Geometry>();
    geometry->setPositions(positions);
    auto node = vn::make_shared<MatrixTransform>();
    node->setMatrix(vn::math::translate(Vec3d(0.0, 0.0, -3.0)));
    node->addChild(geometry);
    auto scene = vn::make_shared<Scene>();
    scene->setRoot(node);
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    PassDesc desc;
    desc.camera  = camera;
    desc.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(desc), 0), nullptr);
    (void)scene->publish();

    struct Updating final : FrameUpdate {
        const sptr<MatrixTransform>& node;
        const sptr<Camera>&          camera;
        const sptr<Scene>&           scene;
        const sptr<vn::Buffer<float>>& positions;
        std::thread::id               called_on{};
        FrameContext                  context{};
        int                           calls{ 0 };

        Updating(const sptr<MatrixTransform>& node_value,
                 const sptr<Camera>&          camera_value,
                 const sptr<Scene>&           scene_value,
                 const sptr<vn::Buffer<float>>& positions_value)
          : node(node_value)
          , camera(camera_value)
          , scene(scene_value)
          , positions(positions_value)
        {}

        void onFrame(const FrameContext& frame) override
        {
            called_on = std::this_thread::get_id();
            context   = frame;
            ++calls;
            node->setMatrix(vn::math::translate(Vec3d(1.0, 0.0, -3.0)));
            camera->lookAt(Vec3d(1.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
            {
                auto edit = positions->edit();
                edit[0]   = 9.0F;
            }
            (void)scene->publish();
        }
    } update(node, camera, scene, positions);

    engine->addFrameUpdate(nullptr);
    engine->addFrameUpdate(&update);
    engine->addFrameUpdate(&update); // idempotent: one registration, one call
    (void)engine->prepare();
    EXPECT_EQ(update.calls, 0) << "prepare() warms the next frame without running frame-start updates";
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(update.calls, 1);
    EXPECT_EQ(update.called_on, std::this_thread::get_id()) << "the update runs on the content thread that drives the frame";
    EXPECT_EQ(update.context.frame_number, engine->frameNumber());
    EXPECT_EQ(update.context.frame_number, 1U) << "the callback sees the frame it is preparing, not the previous one";

    const FrameDescription& frame = engine->frameDescription();
    ASSERT_EQ(frame.passes.size(), 1U);
    ASSERT_TRUE(frame.passes[0].draw.has_value());
    ASSERT_EQ(frame.passes[0].draw->packets.size(), 1U);
    const DrawPacket& draw = frame.passes[0].draw->packets[0];
    ASSERT_NE(draw.commands, nullptr);
    ASSERT_EQ(draw.commands->size(), 1U);
    EXPECT_NEAR((draw.commands->front().model_matrix * vn::math::Point3d(0.0, 0.0, 0.0)).x, 1.0, 1e-9)
        << "the transform edited in the update reached this frame";
    EXPECT_NEAR(draw.view.camera.eye.x, 1.0, 1e-9) << "the camera edited in the update reached this frame";
    const auto& description = *draw.commands->front().description;
    bool found_position = false;
    for (const auto& channel : description.channels()) {
        if (channel.location == vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Position)) {
            found_position = true;
            EXPECT_FLOAT_EQ((*channel.channel.values)[0], 9.0F) << "the buffer byte edit reached this frame";
        }
    }
    EXPECT_TRUE(found_position);

    // REMOVED UPDATES STOP RUNNING; THE REGISTRATION IS BORROWED AND CAN BE DROPPED ONCE REMOVED.
    engine->removeFrameUpdate(&update);
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(update.calls, 1);

    engine->shutdown();
}

TEST(RenderEngineTest, AFrameUpdateWaitsForThePreviousAnswerBeforeItRuns)
{
    // THE PREVIOUS ANSWER IS COMPLETE BEFORE THE NEXT FRAME'S UPDATE RUNS: with EngineThread, a second frame() waits
    // for the first engine half (claimFrame -> waitIdle) and only then invokes the frame update. That is what makes
    // live Buffer/Texture edits in the callback safe without changing Buffer: no engine half is reading them.
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc desc;
    desc.camera  = camera;
    desc.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(desc), 0), nullptr);
    (void)scene->publish();

    struct CountingUpdate final : FrameUpdate {
        std::atomic<int> calls{ 0 };
        void             onFrame(const FrameContext&) override { calls.fetch_add(1); }
    } update;
    engine->addFrameUpdate(&update);

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered();
    EXPECT_EQ(update.calls.load(), 1) << "frame 1's update ran before its engine half entered the device";

    FrameCallOutcome second;
    std::atomic<bool> returned{ false };
    std::thread       driver([&] {
        second = engine->frame();
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    EXPECT_FALSE(returned.load()) << "the next frame waits for the answer in flight";
    EXPECT_EQ(update.calls.load(), 1) << "the next frame's update did not run while the previous engine half was running";

    backend->release();
    driver.join();
    EXPECT_TRUE(returned.load());
    EXPECT_TRUE(second.submitted());
    EXPECT_EQ(update.calls.load(), 2) << "the update ran once the previous answer was complete";
    ASSERT_TRUE(engine->waitForFrame(std::chrono::milliseconds(5000)));

    engine->removeFrameUpdate(&update);
    engine->setFrameThreading(FrameThreading::Inline);
    engine->shutdown();
}

TEST(RenderEngineTest, AThrowingFrameUpdateConsumesNoFrameNumberOrClock)
{
    // A host update that throws leaves this call without a frame: no number, no clock tick and no stuck interval, so
    // the next frame is the first frame and the engine remains usable.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0.0, 0.0, -3.0), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc desc;
    desc.camera  = camera;
    desc.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(desc), 0), nullptr);
    (void)scene->publish();

    struct ThrowingUpdate final : FrameUpdate {
        bool armed{ true };
        void onFrame(const FrameContext&) override
        {
            if (armed) {
                throw std::runtime_error("synthetic update failure");
            }
        }
    } update;
    engine->addFrameUpdate(&update);

    EXPECT_THROW((void)engine->frame(), std::runtime_error);
    EXPECT_EQ(engine->frameNumber(), 0U) << "the throwing update consumed a frame id";

    update.armed = false;
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->frameNumber(), 1U);
    EXPECT_EQ(engine->frameContext().frame_number, 2U) << "the frame clock/number advanced only for the frame that ran";

    engine->removeFrameUpdate(&update);
    engine->shutdown();
}

TEST(RenderEngineTest, OneCameraCullsWithItsOwnShapeInEveryRectangle)
{
    // ONE camera, TWO rectangles: the same eye, the same fov - and, because a camera holds the shape of its
    // picture (see Camera), ONE shape. The rectangles differ, so one of the two pictures is drawn in a shape its
    // camera does not have (a stretched picture - reported, see the engine's mismatch diagnostic); what neither
    // rectangle buys is a different frustum or a walk of its own: the culling and the walk follow the CAMERA.
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(7, 0, -3), nullptr, u8"off-to-the-side"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera); // eye (0,0,5), vertical fov 60, shape 1.0: about +-4.6 wide at that distance

    PassDesc wide_desc;
    wide_desc.camera   = camera;
    wide_desc.content  = scene;
    wide_desc.viewport = Viewport{ 0, 0, 1600, 600 }; // shape 2.67
    PassDesc square_desc;
    square_desc.camera   = camera;
    square_desc.content  = scene;
    square_desc.viewport = Viewport{ 0, 0, 600, 600 }; // shape 1.0
    (void)vn::test::applyPassForTest(engine, std::move(wide_desc), 0);
    (void)vn::test::applyPassForTest(engine, std::move(square_desc), 1);
    (void)scene->publish(); // the host's verb (see Scene::publish)

    const auto        walks_before  = engine->contentCollectCount();
    const auto        reuses_before = engine->contentCollectReuseCount();
    const std::size_t calls_before  = backend->draw_item_counts.size();
    engine->frame();

    // The wide rectangle does not widen the frustum: both passes cull with the camera's own (square) shape, which
    // puts the object off to the side of both.
    ASSERT_EQ(backend->draw_item_counts.size() - calls_before, 2u) << "one draw packet per pass";
    EXPECT_EQ(backend->draw_item_counts[calls_before], 0u) << "the wide rectangle does not hand the camera a wider shape";
    EXPECT_EQ(backend->draw_item_counts[calls_before + 1], 0u);
    EXPECT_EQ(engine->contentCollectCount() - walks_before, 1u) << "one walk for the frame: one camera, one shape, however many rectangles it fills";
    // One describe per pass per frame (the frame runs from the value the compile built): the second pass is served
    // by the memo, and nothing describes anything twice.
    EXPECT_EQ(engine->contentCollectReuseCount() - reuses_before, 1u);

    // Giving the camera a wider shape gives BOTH rectangles the wider view - and the new shape its own walk.
    camera->setAspect(8.0 / 3.0);
    const std::size_t walks_before_wide = engine->contentCollectCount();
    engine->frame();

    ASSERT_EQ(backend->draw_item_counts.size() - calls_before, 4u);
    EXPECT_EQ(backend->draw_item_counts[calls_before + 2], 1u) << "the wide shape holds the off-centre object";
    EXPECT_EQ(backend->draw_item_counts[calls_before + 3], 1u)
        << "and so does the square rectangle the camera was given it for - the picture is stretched, not re-culled";
    EXPECT_EQ(engine->contentCollectCount() - walks_before_wide, 1u) << "one walk per SHAPE the camera has been given";
}

/**
 * @brief A frame answers ONE state: every pass of it reads the publication that stood when it was built.
 *
 * @details
 * - A publication is taken once per frame (see RenderEngine::buildFrameValue), so two passes drawing one scene draw
 *   the same content: a write and its publish that land BEFORE the frame are seen by both, and a write that lands
 *   while the frame is answered changes neither (that half is pinned by ValueChannelTest's frame-in-flight case).
 * - Pinned because the two orders produce the same wire (both draw a triangle), one of them at a position the frame
 *   never agreed on: a pass reading a move another pass made would be two states in one frame.
 */
TEST(RenderEngineTest, AFrameAnswersOneStateSoEveryPassSeesTheSamePublication)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    auto node  = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"mover");
    root->addChild(node);

    // TWO VIEWS, so the two passes cannot share one collected list: a shared list would hide the question.
    auto camera_a = vn::make_shared<Camera>();
    camera_a->lookAt(Vec3d(0, 0, 9), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
    camera_a->setPerspective(60.0, 0.1, 1000.0);
    auto camera_b = vn::make_shared<Camera>();
    camera_b->lookAt(Vec3d(4, 0, 9), Vec3d(4, 0, 0), Vec3d(0, 1, 0));
    camera_b->setPerspective(60.0, 0.1, 1000.0);

    PassDesc first;
    first.name    = u8"first";
    first.camera  = camera_a;
    first.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, first), nullptr);

    PassDesc second;
    second.name    = u8"second";
    second.camera  = camera_b;
    second.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, second), nullptr);

    // The write and its publication land BEFORE the frame is built: both passes must draw it (the frame takes the
    // publication that stood when it was built - see Scene::publish).
    node->setMatrix(vn::math::translate(Vec3d(1.5, 0, -3)));
    (void)scene->publish();

    engine->frame();

    const FrameDescription& frame = engine->frameDescription();
    ASSERT_EQ(frame.passes.size(), 2u);
    ASSERT_TRUE(frame.passes[0].draw.has_value());
    ASSERT_TRUE(frame.passes[1].draw.has_value());
    ASSERT_EQ(frame.passes[0].draw->packets.size(), 1u);
    ASSERT_EQ(frame.passes[1].draw->packets.size(), 1u);
    ASSERT_EQ(frame.passes[0].draw->packets[0].commands->size(), 1u);
    ASSERT_EQ(frame.passes[1].draw->packets[0].commands->size(), 1u);

    const Point3d from_first = (*frame.passes[0].draw->packets[0].commands)[0].model_matrix * Point3d(0, 0, 0);
    const Point3d from_second = (*frame.passes[1].draw->packets[0].commands)[0].model_matrix * Point3d(0, 0, 0);
    EXPECT_NEAR(from_first.x, 1.5, 1e-9) << "the first pass answered the publication that stood when the frame was built";
    EXPECT_NEAR(from_second.x, 1.5, 1e-9);
}

/**
 * @brief A frame is rebuilt from the publication that stood when it was built, never edited in place.
 *
 * @details
 * - The value is per frame (see RenderEngine::buildFrameValue): frame N+1 describes the content as it stands after
 *   the host published, so content that changed between frames is drawn as it is now, not as the frame before saw it.
 */
TEST(RenderEngineTest, AFrameIsRebuiltFromThePublicationThatStood)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    (void)scene->publish();
    PassDesc desc;
    desc.name    = u8"hud";
    desc.camera  = camera;
    desc.content = scene;
    ASSERT_NE(vn::test::applyPassForTest(engine, desc), nullptr);

    engine->frame();
    const FrameDescription& first = engine->frameDescription();
    ASSERT_EQ(first.passes.size(), 1u);
    ASSERT_TRUE(first.passes[0].draw.has_value());
    ASSERT_EQ(first.passes[0].draw->packets.size(), 1u);
    EXPECT_EQ(first.passes[0].draw->packets[0].commands->size(), 1u);

    // The content changes between frames and the host publishes it: the next frame draws what stands now.
    root->addChild(makeTriangleNode(Vec3d(0, 0, -6), nullptr, u8"readout"));
    (void)scene->publish();
    engine->frame();
    ASSERT_TRUE(engine->frameDescription().passes[0].draw.has_value());
    EXPECT_EQ(engine->frameDescription().passes[0].draw->packets[0].commands->size(), 2u)
        << "the value is rebuilt per frame, never edited in place";
}

/**
 * @brief The frame's value is exactly what the frame ran: every pass, every draw, and the facts around them.
 *
 * The frame is a value inside the engine (compileFrame decides the order, the wiring and the problems), and this
 * is that value at the boundary - assembled BEFORE anything is dispatched, which is what the camera holding the
 * shape of its own picture made possible (a description asks the backend nothing). The criterion is the strong
 * one: what the value says and what the backend's own walk received have to line up item for item, so a field the
 * value does not carry (or a pass it does not have) cannot hide.
 */
TEST(RenderEngineTest, TheFrameValueIsEveryPassAndEveryDrawTheFrameRan)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    scene->addLight(Light::createAmbient());
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    // ① a scene pass into an off-screen target, with a sub-viewport and a program override.
    auto target = vn::make_shared<RenderTarget>();
    target->setSize(320, 180);
    auto override_program = vn::graphics::forwardProgram();
    PassDesc first_desc;
    first_desc.name           = u8"scene";
    first_desc.camera         = camera;
    first_desc.content        = scene;
    first_desc.target         = Target::explicitTarget(target);
    first_desc.viewport       = Viewport{ 0, 0, 160, 90 };
    first_desc.program        = override_program;
    // ② a full-screen pass sampling ①'s target.
    PassDesc second_desc;
    second_desc.name          = u8"composite";
    second_desc.kind          = DrawKind::Fullscreen;
    second_desc.camera        = camera;
    second_desc.content       = scene;
    second_desc.program       = vn::graphics::fullscreenCopyProgram();
    second_desc.inputs        = { ImageInput::byTarget(target) };
    // ③ a pass that is enabled and has content but no camera: it issues no DRAW, and still has an entry.
    PassDesc third_desc;
    third_desc.name    = u8"nofview";
    third_desc.content = scene;
    third_desc.target  = Target::explicitTarget(target);
    // ④ a pass with no content at all: it issues NOTHING (not even a target) and says so with no description.
    PassDesc fourth_desc;
    fourth_desc.name   = u8"noscene";
    fourth_desc.camera = camera;
    // ⑤ a disabled pass: it does not run, so it is not in the value at all.
    PassDesc fifth_desc;
    fifth_desc.name    = u8"disabled";
    fifth_desc.camera  = camera;
    fifth_desc.content = scene;
    fifth_desc.enabled = false;

    (void)vn::test::applyPassForTest(engine, std::move(first_desc), 0);
    (void)vn::test::applyPassForTest(engine, std::move(second_desc), 1);
    (void)vn::test::applyPassForTest(engine, std::move(third_desc), 2);
    (void)vn::test::applyPassForTest(engine, std::move(fourth_desc), 3);
    (void)vn::test::applyPassForTest(engine, std::move(fifth_desc), 4);
    (void)scene->publish(); // the host's verb (see Scene::publish)
    engine->frame();

    const FrameDescription& value = engine->frameDescription();
    ASSERT_EQ(value.passes.size(), 4u) << "the four enabled passes; the disabled one does not run";

    // THE PASSES, in run order and with the identity the backend was handed (its per-pass state key).
    ASSERT_EQ(backend->pass_entries.size(), 4u);
    EXPECT_EQ(backend->frames_executed, 1) << "the whole frame arrives in ONE call (see RenderFrameExecutor::executeFrame)";
    EXPECT_EQ(backend->entries_closed, backend->entries) << "every entry is walked to its end";
    for (std::size_t index = 0; index < value.passes.size(); ++index) {
        EXPECT_EQ(value.passes[index].pass, backend->pass_entries[index]) << "entry " << index << " is the pass the backend's walk reached";
    }

    // ① the scene pass: its target, its viewport, its state and its one draw, with the rewritten commands.
    const FrameDescription::Pass& scene_entry = value.passes[0];
    ASSERT_TRUE(scene_entry.draw.has_value());
    const PassDraw& scene_pass = *scene_entry.draw;
    EXPECT_EQ(scene_pass.target, target.get());
    ASSERT_TRUE(scene_pass.viewport.has_value());
    EXPECT_EQ(scene_pass.viewport->width, 160);
    ASSERT_EQ(scene_pass.packets.size(), 1u);
    ASSERT_EQ(backend->render_cameras.size(), 1u);
    EXPECT_TRUE(scene_pass.packets[0].view.camera.view.isEqual(backend->render_cameras[0].view, 1e-12));
    EXPECT_EQ(scene_pass.packets[0].commands->size(), backend->draw_item_counts[0]);
    // 覆盖是 PASS 的事实（见 PassDraw::program_override_description）：命令表是共享的、原样的，画的时候由后端逐命令解析。
    EXPECT_EQ(scene_pass.program_override_description, override_program->description()) << "the pass states the override once, and the backend draws its commands with it";
    EXPECT_NE(scene_pass.packets[0].commands->front().program.get(), override_program.get()) << "the shared command list is never rewritten";

    // ③ BEFORE ②: a pass with no camera issues no DRAW, but the clear it announces IS its effect on the target - it is
    // a writer (see RenderPass::writesTarget), so the pass that samples that target runs after it. Announced at 2 and
    // 1, run at 1 and 2.
    const FrameDescription::Pass& no_view = value.passes[1];
    ASSERT_TRUE(no_view.draw.has_value());
    EXPECT_EQ(no_view.pass->name(), u8"nofview");
    EXPECT_EQ(no_view.draw->target, target.get());
    EXPECT_TRUE(no_view.draw->packets.empty()) << "no camera ⇒ no draw, not a draw of nothing";
    ASSERT_TRUE(no_view.draw->attachment_policy.has_value()) << "and the clear it announces is what makes it a producer";
    EXPECT_EQ(backend->render_cameras.size(), 1u) << "the backend was handed no second draw packet";

    // ② the full-screen pass: a full-screen draw with its source and program, and the input it resolved.
    const FrameDescription::Pass& screen_entry = value.passes[2];
    ASSERT_EQ(screen_entry.inputs.size(), 1u);
    EXPECT_TRUE(screen_entry.inputs[0].isProduced());
    EXPECT_EQ(screen_entry.inputs[0].target, target.get()) << "what its declared input resolved to this frame";
    ASSERT_TRUE(screen_entry.draw.has_value());
    const PassDraw& screen_pass = *screen_entry.draw;
    ASSERT_EQ(screen_pass.packets.size(), 1u);
    EXPECT_EQ(screen_pass.packets[0].kind, DrawKind::Fullscreen);
    EXPECT_EQ(screen_pass.packets[0].source, backend->last_program_source);
    EXPECT_EQ(screen_pass.packets[0].program_description, backend->last_program);
    EXPECT_EQ(backend->program_draws, 1);

    // ④ a pass with no content: an entry with NO description - nothing at all was announced for it, which is a
    // different fact from ③ (where the target and the clear were announced).
    EXPECT_FALSE(value.passes[3].draw.has_value()) << "a scene pass with no scene issues nothing at all, and the value says exactly that";

    // The number of draw packets the value claims is the number the backend was handed.
    std::size_t value_draws = 0;
    for (const FrameDescription::Pass& entry : value.passes) {
        value_draws += entry.draw.has_value() ? entry.draw->packets.size() : 0u;
    }
    EXPECT_EQ(value_draws, backend->render_calls + backend->program_draws);
}

/**
 * @brief The engine runs the frame's VALUE: each pass is described once per frame, and nothing is executed twice.
 *
 * THE CONTRACT OF A VALUE-DRIVEN FRAME, named. The compile describes every enabled pass once
 * (RenderEngine::buildFrameValue), the run announces what came out, and the backend sees exactly ONE frame per call -
 * Pass execution is no longer a virtual pass method, so a pass cannot offer a second drawing path the compile would not
 * see; a subclass customises describe(). Pinned here
 * because the other half of it - "described once" - is what keeps the content walk memo honest (one walk per view
 * per frame, see PassesSharingSceneAndCameraCollectOncePerCameraPerFrame).
 */
TEST(RenderEngineTest, TheEngineRunsTheFrameValueAndDescribesEachPassOnce)
{
    // A FRAME IS ONE VALUE: the compile describes every pass ONCE into the frame it then hands over, and the backend
    // walks that value - so "described once, run once" is visible as one entry per pass per frame, not as a call
    // counter on the node (a plan identifies a pass by name and the engine builds the node; a custom describe() is not
    // a shape the plan expresses - see PassDesc).
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.name    = u8"counted";
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    (void)scene->publish(); // the host's verb (see Scene::publish)
    engine->frame();
    ASSERT_EQ(engine->frameDescription().passes.size(), 1u) << "one entry for the one pass";
    engine->frame();
    ASSERT_EQ(engine->frameDescription().passes.size(), 1u) << "and one again: the value is rebuilt, not appended to";

    EXPECT_EQ(backend->frames_executed, 2) << "one frame per call: the engine announces the value, and no pass is executed a second time";
    // And the pass really did reach the backend - from the value, with its camera and its content.
    ASSERT_EQ(backend->pass_entries.size(), 2u) << "one entry per frame";
    EXPECT_EQ(backend->render_calls, 2);
    ASSERT_EQ(backend->render_cameras.size(), 2u);
    EXPECT_TRUE(backend->render_cameras[1].view.isEqual(camera->viewMatrix(), 1e-12));
    EXPECT_EQ(backend->draw_item_counts[1], 1u);
}

/**
 * @brief A camera whose picture shape is not the rectangle its pass draws into is reported, not silently stretched.
 *
 * ONE CAMERA, ONE PICTURE SHAPE (see Camera): the projection carries the camera's shape, so the rectangle a pass
 * draws into can disagree with it — a shared camera between two panes, a camera nobody gave a shape, a window that
 * the camera was never told about. Each of the two halves is legal on its own (the backend is handed a rectangle
 * and a camera snapshot), so only the engine can see it, and what it looks like is a STRETCHED picture. Reported
 * once per pass: a host dragging a pane changes the rectangle every frame while the mistake stays the same one.
 */
TEST(RenderEngineTest, ACameraWhoseShapeIsNotThePassRectangleIsReportedOnce)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera); // shape 1.0
    PassDesc pass_desc;
    pass_desc.name    = u8"window";
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    const auto pass   = vn::test::applyPassForTest(engine, pass_desc, 0);
    auto area = engine->createArea(engine);
    area->resize(800, 600); // the window pass' rectangle: shape 4:3

    (void)scene->publish(); // the host's verb (see Scene::publish)
    engine->frame();
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::PassProtocolViolation);
    EXPECT_TRUE(received[0].code.std_u8str_view() == u8"engine.compile.picture_shape_mismatch")
        << "the report names its cause by code, so a host can act on it without parsing the sentence";
    EXPECT_TRUE(received[0].subject.std_u8str_view() == u8"window") << "and it names the pass it is about";
    EXPECT_NE(received[0].message.find(u8"window"), vn::String::npos) << "the pass is named";
    EXPECT_NE(received[0].message.find(u8"800x600"), vn::String::npos) << "the rectangle is stated";
    EXPECT_NE(received[0].message.find(u8"1:1"), vn::String::npos) << "and the picture the camera projects for";

    // The same mismatch: said once, not once per frame - even when a resize moves the rectangle, which is the same
    // mistake in a new size, not a new mistake.
    engine->frame();
    area->resize(1600, 1200);
    engine->frame();
    EXPECT_EQ(received.size(), 1u);

    // The camera is given the rectangle's shape: there is nothing left to report, and the episode ends here.
    camera->setAspect(1600.0 / 1200.0);
    engine->frame();
    EXPECT_EQ(received.size(), 1u);

    // Wrong again: a mismatch that was fixed and came back is a NEW episode, not one the engine remembers forever.
    camera->setAspect(1.0);
    engine->frame();
    EXPECT_EQ(received.size(), 2u) << "a mismatch that was fixed and came back is reported again";

    // The pass is taken out of the frame, and comes back with the same mistake: a new episode, since the report is
    // about a pass IN a frame (there was no picture being stretched while it was gone).
    vn::test::removePassForTest(engine, pass.get());
    engine->frame();
    EXPECT_EQ(received.size(), 2u) << "a pass that is not in the frame draws no picture to stretch";
    (void)vn::test::applyPassForTest(engine, pass_desc, 0);
    engine->frame();
    EXPECT_EQ(received.size(), 3u) << "and the same pass back in the frame is a new episode";
}

/**
 * @brief A replaced pass at the removed node's address is a NEW picture-shape episode, not the old one's silence.
 *
 * The episode is joined by the row's registration ticket, never by the pass node's address: a whole-session plan
 * removes the old row before allocating the replacement, so the allocator often hands the removed node's block to
 * its successor. A join on the address then suppresses the new pass' report even though it has never run.
 */
TEST(RenderEngineTest, ARecycledPassAddressDoesNotSuppressANewPictureMismatch)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera); // shape 1.0
    auto area = engine->createArea(engine);
    area->resize(800, 600); // shape 4:3: a mismatch with the camera's picture

    PassDesc first;
    first.name    = u8"first";
    first.camera  = camera;
    first.content = vn::test::emptySceneForTest();
    Plan only_first;
    only_first.passes.push_back(first);
    ASSERT_TRUE(engine->applyPlan(only_first).applied());
    engine->frame();
    ASSERT_EQ(received.size(), 1u);
    ASSERT_EQ(received[0].code.std_u8str_view(), u8"engine.compile.picture_shape_mismatch");
    const RenderPass* const first_address = engine->pass(first.name).get();
    ASSERT_NE(first_address, nullptr);

    // Remove the row (the node is released when the removal's backend release runs), then add fresh declarations
    // until the allocator hands the removed node's address back.
    bool recycled = false;
    for (int round = 0; round < 64 && !recycled; ++round) {
        ASSERT_TRUE(engine->applyPlan(Plan{}).applied());
        PassDesc next = first;
        next.name     = String(u8"next_") + String::number(round);
        Plan only_next;
        only_next.passes.push_back(next);
        ASSERT_TRUE(engine->applyPlan(only_next).applied());
        const sptr<RenderPass> pass = engine->pass(next.name);
        ASSERT_NE(pass, nullptr);
        engine->frame();
        ASSERT_EQ(received.size(), static_cast<std::size_t>(round) + 2U)
            << "the new pass has never run, so it must report its own picture mismatch";
        recycled = pass.get() == first_address;
    }
    if (!recycled) {
        GTEST_SKIP() << "this allocator did not hand the removed pass' address back";
    }
}

/**
 * @brief A pass' SUB-VIEWPORT is what its camera is measured against, and a full-screen pass is not measured at all.
 *
 * The rectangle a pass draws into is its viewport when it named one (the whole target otherwise), which is why a
 * picture-in-picture camera is shaped for the box and not for the surface it sits in. A FullscreenPass is the one kind
 * that is never measured: its full-screen triangle is built in clip space and reads no projection (see
 * BuiltinShaders::fullscreenVertexProgram), so its camera states the view the shading is computed in - the box it
 * composites into cannot stretch it, whatever shape either of them has.
 */
TEST(RenderEngineTest, TheRectangleIsThePassViewportAndAFullscreenPassIsNotMeasured)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    setIdentityRoot(*scene)->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    // A corner preview: a sub-rectangle of the window, projected for its own shape - which is what it is given.
    PassDesc preview_desc;
    preview_desc.name     = u8"preview";
    preview_desc.camera   = camera;
    preview_desc.content  = scene;
    preview_desc.viewport = Viewport{ 600, 0, 400, 400 }; // shape 1.0, the camera's own
    (void)vn::test::applyPassForTest(engine, std::move(preview_desc), 0);
    auto area = engine->createArea(engine);
    area->resize(800, 600); // the SURFACE is 4:3, the pass draws into a square

    (void)scene->publish(); // the host's verb (see Scene::publish)
    engine->frame();
    EXPECT_EQ(received.size(), 0u) << "the camera is shaped for the box it draws into, not for the surface";

    // The same camera in the full window (4:3, its own picture 1:1): that IS a stretched picture.
    PassDesc full_desc;
    full_desc.name    = u8"full";
    full_desc.camera  = camera;
    full_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(full_desc), 1);
    engine->frame();
    ASSERT_EQ(received.size(), 1u);
    EXPECT_NE(received[0].message.find(u8"full"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"800x600"), vn::String::npos) << "the whole surface, no viewport named";

    // A FullscreenPass composites with a full-screen program: its camera states the view the shading is computed in,
    // and the rectangle it lands in cannot stretch what a clip-space triangle draws. Its input resolves, so it
    // really is a drawing pass in this frame - and it draws into the whole (4:3) window with a 1:1 camera.
    auto source = vn::make_shared<RenderTarget>();
    source->setSize(400, 400);
    PassDesc producer_desc;
    producer_desc.name        = u8"gbuffer";
    producer_desc.camera      = camera;
    producer_desc.content     = scene;
    producer_desc.target      = Target::explicitTarget(source);
    producer_desc.output      = Output::nameOnly(u8"GBuffer");
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), 2);

    PassDesc screen_desc;
    screen_desc.name        = u8"copy";
    screen_desc.kind        = DrawKind::Fullscreen;
    screen_desc.camera      = camera;
    screen_desc.content     = scene;
    screen_desc.program     = vn::graphics::fullscreenCopyProgram();
    screen_desc.inputs      = { ImageInput::byName(u8"GBuffer") };
    (void)vn::test::applyPassForTest(engine, std::move(screen_desc), 3);

    engine->frame();
    ASSERT_EQ(backend->program_draws, 1) << "the full-screen pass drew (its input resolved)";
    EXPECT_EQ(received.size(), 1u) << "a full-screen pass is not measured against its rectangle";
}

/**
 * @brief An unresolved declared pass input is reported, not silently empty.
 *
 * A FullscreenPass keeps the first input that resolves and draws nothing when there
 * is none, so a pass whose producer did not run this frame (disabled, removed,
 * renamed, or ordered after it) used to lose its content without a word — the
 * wiring is the engine's job, and only the engine can see it (the backend just
 * gets a pass with no source). Reported once per pass, and re-armed when the
 * input resolves again.
 */
TEST(RenderEngineTest, UnresolvedDeclaredInputIsReportedOnceAndRearmed)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    // A consumer of "GBuffer", and a producer of that name that does not RUN this frame. The plan is valid (the name
    // is stated by a row); what the compile reports is that nothing produced it THIS frame.
    PassDesc consumer_desc;
    consumer_desc.name        = u8"light";
    consumer_desc.kind        = DrawKind::Fullscreen;
    consumer_desc.camera      = camera;
    // A drawable FullscreenPass names its program (see FullscreenPass): this test is about the wiring, so the
    // pass has to be valid apart from the one thing under test.
    consumer_desc.program     = vn::graphics::fullscreenCopyProgram();
    consumer_desc.inputs      = { ImageInput::byName(u8"GBuffer") };
    PassDesc producer_desc;
    producer_desc.name        = u8"gbuffer";
    producer_desc.camera      = camera;
    producer_desc.target      = Target::explicitTarget(vn::make_shared<RenderTarget>());
    producer_desc.output      = Output::nameOnly(u8"GBuffer");
    producer_desc.enabled     = false;
    const auto producer       = vn::test::applyPassForTest(engine, std::move(producer_desc), -1);
    (void)vn::test::applyPassForTest(engine, std::move(consumer_desc), 0);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"GBuffer"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"light"), vn::String::npos);

    // Still missing: reported once, not once per frame.
    engine->frame();
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    EXPECT_EQ(received.size(), 1u);

    // The producer runs: the input resolves, nothing more to say.
    vn::test::updatePassForTest(engine, producer, [](PassDesc& stated) { stated.enabled = true; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // The producer stops again: the same problem, so it is reported again.
    vn::test::updatePassForTest(engine, producer, [](PassDesc& stated) { stated.enabled = false; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);
    EXPECT_EQ(received.size(), 2u);
}

/**
 * @brief Two producers under ONE output name are reported, not silently last-wins.
 *
 * The named-output registry is a flat map keyed by the output name, so a second producer under a
 * name a consumer already resolves simply overwrites the first: the consumer samples a target the
 * caller never wired it to — and each pass on its own is perfectly valid, so nothing else can see
 * it. Reported once per episode, like the unresolved-input case next to it.
 */
TEST(RenderEngineTest, TwoProducersUnderOneOutputNameAreReportedOnce)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    const auto make_producer = [&camera](const vn::String& name, sptr<RenderTarget> target) {
        PassDesc desc;
        desc.name        = name;
        desc.camera      = camera;
        desc.target      = Target::explicitTarget(std::move(target));
        desc.output      = Output::nameOnly(u8"shared");
        return desc;
    };
    const auto first       = vn::test::applyPassForTest(engine, make_producer(u8"first", vn::make_shared<RenderTarget>()), -2);
    const PassDesc second_desc = make_producer(u8"second", vn::make_shared<RenderTarget>());
    const auto second      = vn::test::applyPassForTest(engine, second_desc, -1);
    (void)first;

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"shared"), vn::String::npos);

    // The same collision next frame is the SAME episode: not one message per frame.
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // One producer leaves: the name is wired again, so the report re-arms...
    vn::test::removePassForTest(engine, second.get());
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // ...and the collision coming back is reported again.
    (void)vn::test::applyPassForTest(engine, second_desc, -1);
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);
    EXPECT_EQ(received.size(), 2u);
}

/**
 * @brief An output name the engine cannot publish is reported, not dropped silently.
 *
 * The named-output registry maps a name to a SAMPLEABLE target, so a pass that publishes while it
 * renders into the window (no render target) asks for something the engine cannot do. Dropping it
 * silently leaves the mistake pointing at the wrong place: a consumer of that name finds nothing
 * and is told "nothing produced it this frame", which accuses the consumer of a wiring bug the
 * PRODUCER made. Reported once per episode, like every other wiring problem.
 */
TEST(RenderEngineTest, PublishingANameWithoutARenderTargetIsReported)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    PassDesc presenter_desc;
    presenter_desc.name        = u8"presenter";
    presenter_desc.camera      = camera;
    presenter_desc.output      = Output::nameOnly(u8"SceneColor"); // renders into the window: nothing to publish
    const auto presenter       = vn::test::applyPassForTest(engine, std::move(presenter_desc), 0);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"presenter"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"SceneColor"), vn::String::npos);

    // The same problem next frame is the same episode: one message, not one per frame.
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // Giving the pass a target makes the publication possible, which ends the episode...
    vn::test::updatePassForTest(engine, presenter, [](PassDesc& stated) { stated.target = Target::explicitTarget(vn::make_shared<RenderTarget>()); });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    // ...so taking it away again is a NEW episode, reported again.
    vn::test::updatePassForTest(engine, presenter, [](PassDesc& stated) { stated.target = Target{}; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);
    EXPECT_EQ(received.size(), 2u);
}

/**
 * @brief A declaration change lands in the frame that follows it, with nothing to notify.
 *
 * What this replaces: the checks used to run only when a declaration "moved" (every pass had a wiring
 * revision for the engine to compare, and the host's bindings had a flag), because running them per frame
 * meant building a map of who fills what for every pass and every attachment to answer a question whose answer
 * had not changed. The frame is COMPILED from the declarations now, so the same work answers a question about
 * THIS frame - and there is no revision to bump, no gate to forget and no host-side flag to keep in step. What
 * this pins is the pair of facts that replaced the gate: a declaration is read by the next frame, and a wrong
 * one is still an EPISODE (once while it lasts, again when it comes back).
 */
TEST(RenderEngineTest, ADeclarationChangeLandsInTheFrameThatFollowsIt)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    PassDesc main_desc;
    main_desc.camera = camera;
    const auto main_pass = vn::test::applyPassForTest(engine, main_desc, 0);

    // A steady frame stream says nothing, and stays that way when a declaration moves LEGALLY: the frame
    // simply uses the new declaration.
    engine->frame();
    engine->frame();
    const std::size_t quiet        = engine->diagnosticCount();
    auto              first_target = vn::make_shared<RenderTarget>();
    vn::test::updatePassForTest(engine, main_pass, [&first_target](PassDesc& stated) { stated.target = Target::explicitTarget(first_target); });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), quiet) << "a pass drawing into a target is not a problem to report";

    // A declaration that becomes WRONG in place is reported by the frame that sees it - no setter had to tell
    // the engine it moved - and it stays ONE episode while it lasts.
    vn::test::updatePassForTest(engine, main_pass, [](PassDesc& stated) { stated.output = Output::nameOnly(u8"SceneColor"); });
    engine->frame();
    const std::size_t problems_before = engine->diagnosticCount();
    vn::test::updatePassForTest(engine, main_pass, [](PassDesc& stated) { stated.target = Target{}; }); // publishes an output name while rendering into the window
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), problems_before + 1u) << "promising an output while rendering into the window is reported by the next frame";
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), problems_before + 1u) << "still one episode, not one per frame";

    // Fixed, then broken again: that is a NEW episode (the compile forgot the problem when it went away).
    vn::test::updatePassForTest(engine, main_pass, [&first_target](PassDesc& stated) { stated.target = Target::explicitTarget(first_target); });
    engine->frame();
    vn::test::updatePassForTest(engine, main_pass, [](PassDesc& stated) { stated.target = Target{}; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), problems_before + 2u) << "a wire that breaks again is reported again";

    // The host's bindings are declarations the compile reads as well, and publish()/unpublish() have no pass to
    // state a revision through: what a frame resolves through a name is decided by the compile, so withdrawing
    // a binding is felt by the next frame with nothing to mark.
    auto host_target = vn::make_shared<RenderTarget>();
    engine->publish(u8"Host", host_target);
    engine->frame();
    EXPECT_EQ(engine->resolve(u8"Host"), host_target.get()) << "the compile reads the binding every frame";
    engine->unpublish(u8"Host");
    EXPECT_EQ(engine->resolve(u8"Host"), nullptr) << "and stops answering it as soon as the host withdraws it";
}

/**
 * @brief A pass declared as a VALUE: no subclass, no setter chain, and the plan says what it was.
 *
 * The point of the descriptor entry (M7's "adding a pass is adding a descriptor"): a caller that wants a pass
 * writes one, and the engine decides how to execute it. What the plan reports is the declaration as the frame
 * saw it - including the STAGE it asked for, which is the order it runs at, and the name a human reads.
 */
TEST(RenderEngineTest, APassCanBeDeclaredAsAValueAndRunsLikeAnyOther)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto scene  = vn::make_shared<Scene>();
    auto target = vn::make_shared<RenderTarget>();

    PassDesc desc;
    desc.name          = u8"declared_pass";
    desc.stage         = PassStage::Shading;
    desc.kind          = DrawKind::Scene;
    desc.camera        = camera;
    desc.content       = scene;
    desc.target        = vn::graphics::Target::explicitTarget(target);
    desc.output        = Output::nameOnly(u8"SceneColor");
    desc.attachments   = AttachmentPolicy{};
    vn::test::registerPassForTest(engine, desc);

    engine->frame();

    const FrameTable plan = engine->frameTable();
    ASSERT_EQ(plan.passes.size(), 1u);
    EXPECT_EQ(plan.passes[0].name, vn::String(u8"declared_pass"));
    EXPECT_EQ(plan.passes[0].order, passStageOrder(PassStage::Shading)) << "the stage is the order: nobody picks an order number for a declared pass";
    EXPECT_EQ(plan.passes[0].target, target.get());
    EXPECT_TRUE(plan.passes[0].clears_color);
    EXPECT_EQ(engine->resolve(u8"SceneColor"), target.get()) << "and it published the name it declared";

    // A DISABLED declaration keeps its row and costs nothing.
    PassDesc disabled;
    disabled.name    = u8"declared_pass_disabled";
    disabled.kind    = DrawKind::Scene;
    disabled.camera  = camera;
    disabled.content = scene;
    disabled.enabled = false;
    vn::test::registerPassForTest(engine, disabled);
    engine->frame();
    const FrameTable with_disabled = engine->frameTable();
    ASSERT_EQ(with_disabled.passes.size(), 2u);
    EXPECT_FALSE(with_disabled.passes[1].enabled);
    EXPECT_EQ(with_disabled.passes[1].record_micros, 0u) << "a pass that does not run has no cost";
}

/**
 * @brief The same value entry declares a SCREEN pass: the kind picks the execution, the declaration the picture.
 *
 * Before M7 this was the one pass kind a host had to have a class for (FullscreenPass), and its program/inputs had
 * to be wired by hand. Now the kind says how it executes and everything else is the declaration - so a
 * compositing step is a value like any other, and the mock backend can be asked whether the draw happened with
 * the source the compile RESOLVED (not the source the caller guessed).
 */
TEST(RenderEngineTest, AFullscreenPassCanBeDeclaredAsAValueToo)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto scene  = vn::make_shared<Scene>();
    auto source = vn::make_shared<RenderTarget>();

    // The producer: an ordinary scene pass that publishes what the full-screen pass samples.
    PassDesc producer;
    producer.name        = u8"scene";
    producer.kind        = DrawKind::Scene;
    producer.camera      = camera;
    producer.content     = scene;
    producer.target      = vn::graphics::Target::explicitTarget(source);
    producer.output      = Output::nameOnly(u8"SceneColor");
    vn::test::registerPassForTest(engine, producer);

    // The consumer: a full-screen pass that samples the published name through a program.
    PassDesc compose;
    compose.name        = u8"compose";
    compose.stage       = PassStage::Transparent;
    compose.kind        = DrawKind::Fullscreen;
    compose.camera      = camera;
    compose.program     = fullscreenCopyProgram();
    compose.inputs      = { ImageInput::byName(vn::String(u8"SceneColor")) };
    vn::test::registerPassForTest(engine, compose);

    engine->frame();
    EXPECT_EQ(backend->program_draws, 1u) << "the declared full-screen pass drew through its program";
    EXPECT_EQ(backend->last_program_source, source.get()) << "with the target the compile resolved for it";
    EXPECT_TRUE(backend->last_program_camera.view.isEqual(camera->viewMatrix(), 1e-12));

    const FrameTable plan = engine->frameTable();
    ASSERT_EQ(plan.passes.size(), 2u);
    EXPECT_EQ(plan.passes[1].name, vn::String(u8"compose"));
    EXPECT_EQ(plan.passes[1].inputs.size(), 1u);
    EXPECT_EQ(plan.passes[1].inputs[0], vn::String(u8"name:SceneColor"))
        << "the plan lists what the pass DECLARED (the resolved address is the frame's business)";
}

/**
 * @brief A declaration states a clear policy only when it HAS one; otherwise the pass' kind decides.
 *
 * The descriptor is not a second set of defaults to keep in step with the node's: silence means "the kind's
 * policy", which is the only reading that keeps a declared pass and a hand-built one the same pass. It matters
 * most where the kinds disagree - a full-screen pass composites over what is already there, so a stated clear
 * default of true would repaint the target it was about to draw over.
 */
TEST(RenderEngineTest, ADeclaredPassClearsTheWayItsKindDoesUntilItSaysOtherwise)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto camera = vn::make_shared<Camera>();

    // Silently declared full-screen pass: it keeps the kind's "never clears" and the kind's depth policy.
    PassDesc copy;
    copy.name            = u8"copy";
    copy.kind            = DrawKind::Fullscreen;
    copy.camera          = camera;
    copy.program         = fullscreenCopyProgram();
    const auto copy_node = vn::test::applyPassForTest(engine, copy);
    ASSERT_NE(copy_node, nullptr);
    EXPECT_FALSE(copy_node->isClearEnabled()) << "a silent declaration must not turn a full-screen pass' clear on";
    EXPECT_FALSE(copy_node->shouldClearDepth());

    // Silently declared scene pass: the other way round, and it clears to the colour a hand-built pass does.
    PassDesc opaque;
    opaque.name            = u8"opaque";
    opaque.camera          = camera;
    const auto opaque_node = vn::test::applyPassForTest(engine, opaque);
    ASSERT_NE(opaque_node, nullptr);
    EXPECT_TRUE(opaque_node->isClearEnabled());
    EXPECT_EQ(opaque_node->clearColor(), Color(51, 51, 51, 255).toLinear())
        << "the default is the #333333 grey a host would pick, stated in display space and decoded once";

    // A declaration that states the policy wins over the kind, on each of the three axes on its own.
    PassDesc tinted;
    tinted.name            = u8"tinted";
    tinted.camera          = camera;
    tinted.attachments     = AttachmentPolicy(Color(10, 20, 30, 255).toLinear(), false);
    const auto tinted_node = vn::test::applyPassForTest(engine, tinted);
    ASSERT_NE(tinted_node, nullptr);
    EXPECT_TRUE(tinted_node->isClearEnabled());
    EXPECT_EQ(tinted_node->clearColor(), Color(10, 20, 30, 255).toLinear());
    EXPECT_FALSE(tinted_node->shouldClearDepth());
}

/**
 * @brief A transient target is declared, allocated, shared, replaced and let go of - by the compile.
 *
 * The pass says which IMAGE it needs and what shape it must have; the frame owns the target. What this pins is
 * the whole lifetime, which is what "no host has to own the G-buffer anymore" rests on: one target per declared
 * identity (a second declaration of the same identity and shape SHARES it), the SAME target across a steady
 * frame stream (nothing is reallocated per frame), a REPLACEMENT when the declared shape changes, and nothing
 * left behind when the declaration goes away.
 */
TEST(RenderEngineTest, ATransientTargetIsOnePerDeclaredImageAndTheCompileOwnsIt)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());
    auto area = engine->createArea(engine);
    area->resize(320, 180);

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto scene = vn::make_shared<Scene>();

    const auto declare = [&](const vn::String& name, int width, int height, bool depth) {
        PassDesc desc;
        desc.name    = name;
        desc.kind    = DrawKind::Scene;
        desc.camera  = camera;
        desc.content = scene;
        // ONE Target value: the identity and shape it asks for (see Target), and the extent only when it states one.
        vn::graphics::TransientShape shape;
        shape.colors = { RenderTarget::ColorFormat::RGBA8 };
        shape.depth  = depth ? std::optional<RenderTarget::DepthFormat>(RenderTarget::DepthFormat::D24) : std::nullopt;
        desc.target = vn::graphics::Target::transient(u8"gbuffer",
                                                     shape,
                                                     width > 0 && height > 0 ? std::optional<vn::graphics::Extent>(vn::graphics::Extent{ width, height })
                                                                             : std::nullopt);
        vn::test::registerPassForTest(engine, desc);
    };

    // Declared with no explicit extent: the shape follows the surface the frame is presenting.
    declare(u8"gbuffer_pass", 0, 0, true);
    EXPECT_EQ(engine->transientTarget(u8"gbuffer"), nullptr)
        << "before the first compiled frame there is no transient: it is the compile's product, not the build's";
    engine->frame();
    ASSERT_EQ(engine->transientTargetCount(), 1u) << "one declaration, one target";
    const RenderTarget* const first = engine->frameTable().passes[0].target;
    ASSERT_NE(first, nullptr) << "the declare-then-draw hand-off gives the pass the target it asked for";
    EXPECT_EQ(engine->transientTarget(u8"gbuffer"), first) << "the owner reaches the instance through the identity it declared";
    EXPECT_EQ(engine->transientTarget(u8"nothing_declares_this"), nullptr) << "an identity nobody declared is not a target, it is nothing";
    EXPECT_EQ(first->width(), 320);
    EXPECT_EQ(first->height(), 180);
    EXPECT_TRUE(first->hasDepth()) << "the declaration asked for a depth attachment";

    for (int frame = 0; frame < 4; ++frame) {
        engine->frame();
        ASSERT_EQ(engine->transientTargetCount(), 1u);
        EXPECT_EQ(engine->frameTable().passes[0].target, first) << "a steady frame stream reallocates nothing";
    }

    // A second pass declaring the SAME image and shape shares the target: one image, one attachment.
    declare(u8"gbuffer_second", 0, 0, true);
    engine->frame();
    EXPECT_EQ(engine->transientTargetCount(), 1u);
    ASSERT_EQ(engine->frameTable().passes.size(), 2u);
    EXPECT_EQ(engine->frameTable().passes[1].target, first) << "the same declaration is the same target";
    vn::test::removePassForTest(engine, const_cast<RenderPass*>(engine->frameTable().passes[1].pass));
    engine->frame();
    EXPECT_EQ(engine->transientTargetCount(), 1u) << "the first declaration still needs it";

    // A DIFFERENT shape is a different target: the attachments of a built one cannot change.
    vn::test::clearPassesForTest(engine);
    engine->frame();
    EXPECT_EQ(engine->transientTargetCount(), 0u) << "nothing declares it any more, so the compile let it go";
    EXPECT_EQ(engine->transientTarget(u8"gbuffer"), nullptr) << "and the query answers with what is live now";

    declare(u8"gbuffer_pass", 640, 360, false);
    engine->frame();
    ASSERT_EQ(engine->transientTargetCount(), 1u);
    const RenderTarget* const second = engine->frameTable().passes[0].target;
    EXPECT_NE(second, nullptr);
    EXPECT_EQ(second->width(), 640) << "the declared extent is the built extent";
    EXPECT_EQ(second->height(), 360);
    EXPECT_FALSE(second->hasDepth()) << "and the declared attachment set is the built one";
    EXPECT_EQ(engine->transientTarget(u8"gbuffer"), second) << "a new shape is a NEW instance, and the query answers with the live one";
    // The released instance is NOT witnessed by its ADDRESS: a freed target's memory may be handed straight back
    // to the next one (measured 2026-10-11: the same pointer came back once in a few runs, which made this line a
    // test of the allocator). What the engine promises is the live instance's extent and that only ONE exists -
    // which is exactly why a handle kept across a resize describes a target the compile has let go.
    EXPECT_EQ(engine->transientTargetCount(), 1u);
    EXPECT_EQ(engine->transientTarget(u8"gbuffer")->width(), 640);

    // the engine's OWN targets go back when it shuts down. The device is borrowed and may outlive the
    // engine (one device can serve several), so a table dropped in silence would leave it holding storage for targets
    // nothing will ever name again - and no `releaseRenderTarget` announcement would ever retire it.
    engine->shutdown();
    EXPECT_EQ(engine->transientTargetCount(), 0u) << "a torn-down engine hands the device back what it declared";
}

/**
 * @brief A transient that states no extent is the frame's area in DEVICE pixels, like every other off-screen size.
 *
 * `Target::extent` says DEVICE pixels while `EngineFrame::width` / `height` are the LOGICAL surface the frame was laid
 * out on, so "the frame's area" has to be converted once - the same truncating conversion (`PixelGeometry.hpp`'s
 * toDeviceSize) the built-in recipe's off-screen targets and `PassChain::resize` already use. A logical size taken
 * as a device size halves every texel on a HiDPI surface, and nothing downstream can see it: the picture is soft and
 * every size comparison still agrees with itself.
 */
TEST(RenderEngineTest, ATransientWithoutAnExtentIsSizedInDevicePixels)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());
    auto area = engine->createArea(engine);

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto scene = vn::make_shared<Scene>();

    PassDesc desc;
    desc.name    = u8"blur_pass";
    desc.kind    = DrawKind::Scene;
    desc.camera  = camera;
    desc.content = scene;
    // NO EXTENT: the declaration asks for "the frame's area", whose unit `Target::extent` states as DEVICE pixels.
    desc.target = vn::graphics::Target::transient(u8"blur");
    vn::test::registerPassForTest(engine, desc);

    area->resize(320, 200, 2.0);
    engine->frame();
    const vn::rptr<RenderTarget> twice = engine->transientTarget(u8"blur");
    ASSERT_NE(twice, nullptr) << "the compile built the transient the declaration asked for";
    EXPECT_EQ(twice->width(), 640) << "a 320-logical-wide frame on a 2:1 surface is 640 device pixels wide";
    EXPECT_EQ(twice->height(), 400) << "a 200-logical-high frame on a 2:1 surface is 400 device pixels high";

    // THE ROUNDING IS toDeviceSize'S, so a transient and a pane of the same area cannot disagree by a texel: the
    // conversion truncates (320 * 1.5 and 200 * 1.5 land on whole pixels here; 201 * 1.5 does not).
    area->resize(320, 200, 1.5);
    engine->frame();
    const vn::rptr<RenderTarget> one_and_a_half = engine->transientTarget(u8"blur");
    ASSERT_NE(one_and_a_half, nullptr);
    EXPECT_EQ(one_and_a_half->width(), 480);
    EXPECT_EQ(one_and_a_half->height(), 300);

    area->resize(201, 101, 1.5); // 301.5 x 151.5: the conversion the rest of the module uses truncates
    engine->frame();
    const vn::rptr<RenderTarget> fractional = engine->transientTarget(u8"blur");
    ASSERT_NE(fractional, nullptr);
    EXPECT_EQ(fractional->width(), 301) << "a transient must round like PassChain::resize / AxisGizmo, not to nearest";
    EXPECT_EQ(fractional->height(), 151);

    engine->shutdown();
}

/**
 * @brief A host that publishes a name without a target is told, not ignored.
 *
 * The host-facing half of the same rule: publish() exists so an application can hand a target to
 * by-name consumers, and a null target means there is nothing to hand out. Ignoring it silently
 * leaves the host believing the name is served.
 */
TEST(RenderEngineTest, PublishingANullTargetIsReported)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    engine->publish(u8"External", sptr<RenderTarget>(nullptr));

    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"External"), vn::String::npos);
    EXPECT_EQ(engine->resolve(u8"External"), nullptr);

    // The same call again is the same episode; a real target ends it, so the next failed publish
    // is a new episode.
    engine->publish(u8"External", sptr<RenderTarget>(nullptr));
    EXPECT_EQ(received.size(), 1u);
    engine->publish(u8"External", vn::make_shared<RenderTarget>());
    engine->publish(u8"External", sptr<RenderTarget>(nullptr));
    EXPECT_EQ(received.size(), 2u);
}

/**
 * @brief One wire, one message: the name and the object declarations report different mistakes.
 *
 * A pass may declare its output by name, as an image, as a whole target — or several of them. Two
 * such passes can go wrong in two independent ways, and each is reported by exactly one check:
 *   * they claim the SAME target (both write it, both promise it) -> the wiring check reports the
 *     claim, and the name map sees one name for ONE target, which is not a collision at all;
 *   * they publish the SAME name for DIFFERENT targets -> the name map reports it, and the wiring
 *     check sees two targets claimed by one pass each, which is legal wiring.
 * Pinned here so the three declarations cannot start reporting one mistake twice.
 */
TEST(RenderEngineTest, OneWireIsReportedByOneCheckWhetherDeclaredByNameOrObject)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    const auto make_pass = [&camera](const vn::String& name, sptr<RenderTarget> target, sptr<RenderTarget> promise) {
        PassDesc desc;
        desc.name        = name;
        desc.camera      = camera;
        desc.target      = Target::explicitTarget(std::move(target));
        desc.output      = promise != nullptr ? Output::wholeTarget(u8"shared") : Output::nameOnly(u8"shared");
        return desc;
    };

    // Two producers writing ONE target and publishing one name: the claim is the mistake (the name
    // map sees a single target under the name), so the object check reports it — once. The target
    // needs an attachment: a promise is validated per IMAGE, and a target with none has no image to
    // claim.
    auto shared_target = vn::make_shared<RenderTarget>();
    shared_target->attachColor(RenderTarget::ColorFormat::RGBA8);
    const auto first  = vn::test::applyPassForTest(engine, make_pass(u8"first", shared_target, shared_target), -2);
    const auto second = vn::test::applyPassForTest(engine, make_pass(u8"second", shared_target, shared_target), -1);
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_NE(received[0].message.find(u8"claim"), vn::String::npos);
    vn::test::removePassForTest(engine, first.get());
    vn::test::removePassForTest(engine, second.get());

    // Two producers writing DIFFERENT targets under one name: the name map reports it — once — and
    // the claims are legal wiring (one pass each).
    received.clear();
    auto third_target = vn::make_shared<RenderTarget>();
    third_target->attachColor(RenderTarget::ColorFormat::RGBA8);
    auto fourth_target = vn::make_shared<RenderTarget>();
    fourth_target->attachColor(RenderTarget::ColorFormat::RGBA8);
    (void)vn::test::applyPassForTest(engine, make_pass(u8"third", third_target, nullptr), -2);
    (void)vn::test::applyPassForTest(engine, make_pass(u8"fourth", fourth_target, nullptr), -1);
    engine->frame();
    ASSERT_EQ(received.size(), 1u);
    EXPECT_NE(received[0].message.find(u8"shared"), vn::String::npos);
}

/**
 * @brief Publishing the SAME target under one name from two passes is not a collision.
 *
 * AppShellUi registers two passes that publish one shared target under one name; a consumer
 * resolves the same image either way, so reporting that would be noise.
 */
TEST(ImageRefTest, LabelKindAndBindingRoundTrip)
{
    // An ImageRef identifies one image: a label for diagnostics, a kind, and the image it currently
    // is. Unbound is the initial state (a producer that has not run yet), not an error.
    auto color = vn::make_shared<ImageRef>(u8"GBuffer.color");
    EXPECT_EQ(color->label(), u8"GBuffer.color");
    EXPECT_EQ(color->kind(), ImageRef::Kind::Color);
    EXPECT_FALSE(color->isBound());
    EXPECT_EQ(color->target(), nullptr);
    EXPECT_EQ(color->attachment(), 0);

    auto depth = vn::make_shared<ImageRef>(u8"GBuffer.depth", ImageRef::Kind::Depth);
    EXPECT_EQ(depth->kind(), ImageRef::Kind::Depth);

    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(320, 180);
    color->bind(target, 2);
    EXPECT_TRUE(color->isBound());
    EXPECT_EQ(color->target(), target.get());
    EXPECT_EQ(color->attachment(), 2);

    // Unbinding is how "the image is gone" is expressed, so a consumer can
    // never be handed a stale one - and it is the ordinary bind() with nothing
    // to bind, not a second spelling of the same act.
    color->bind(nullptr);
    EXPECT_FALSE(color->isBound());
    EXPECT_EQ(color->target(), nullptr);
    EXPECT_EQ(color->attachment(), 0);
}

/**
 * @brief A bound image keeps its target alive: the hand-off describes itself.
 *
 * The host owns the target, but an image that merely referenced it would leave a consumer holding a
 * dangling image the moment its owner dropped the target, and the wiring mistake would only surface
 * later as a crash or a blank frame. The strong reference here is what makes "image->target()" safe
 * to read at any time.
 */
TEST(ImageRefTest, HoldsItsTargetAlive)
{
    auto image = vn::make_shared<ImageRef>(u8"GBuffer.color");
    {
        auto target = vn::make_shared<RenderTarget>();
        target->setSize(64, 32);
        image->bind(target, 1);
    }
    // The owner is gone; the image is still bound.
    ASSERT_TRUE(image->isBound());
    ASSERT_NE(image->target(), nullptr);
    EXPECT_EQ(image->target()->width(), 64);
    EXPECT_EQ(image->target()->height(), 32);
    EXPECT_EQ(image->attachment(), 1);
}

TEST(RenderPassTest, ObjectTypedOutputAndInputImages)
{
    // The object-typed output and input lists are two fields of the declaration, in declaration order.
    auto color = vn::make_shared<ImageRef>(u8"SceneColor");
    auto depth = vn::make_shared<ImageRef>(u8"SceneDepth", ImageRef::Kind::Depth);
    auto whole = vn::make_shared<RenderTarget>();

    PassDesc desc;
    desc.output = Output::oneImage(u8"SceneColor", color);
    EXPECT_EQ(desc.output.kind(), Output::Kind::Image);
    EXPECT_EQ(desc.output.name(), u8"SceneColor");
    EXPECT_EQ(desc.output.image(), color.get());
    desc.inputs.push_back(ImageInput::byImage(color));
    desc.inputs.push_back(ImageInput::byImage(depth));
    desc.inputs.push_back(ImageInput::byTarget(whole));
    RenderPass pass;
    vn::graphics::detail::PassNode::adopt(pass, desc);
    EXPECT_EQ(pass.output(), color.get());

    // ONE LIST, FOUR IDENTITIES: the order the caller writes is the order every reader sees, whatever identity
    // an entry names - and the output is a separate field, not a fifth input list.
    ASSERT_EQ(pass.inputs().size(), 3u);
    EXPECT_EQ(pass.inputs()[0].kind(), ImageInput::Kind::Image);
    EXPECT_EQ(pass.inputs()[0].image(), color.get());
    EXPECT_EQ(pass.inputs()[1].kind(), ImageInput::Kind::Image);
    EXPECT_EQ(pass.inputs()[1].image(), depth.get());
    EXPECT_EQ(pass.inputs()[2].kind(), ImageInput::Kind::Target);
    EXPECT_EQ(pass.inputs()[2].target(), whole.get());

    EXPECT_EQ(pass.output(), color.get());
    EXPECT_EQ(pass.outputName(), u8"SceneColor");

    PassDesc cleared = pass.declaration();
    cleared.inputs.clear();
    vn::graphics::detail::PassNode::adopt(pass, std::move(cleared));
    EXPECT_TRUE(pass.inputs().empty());
    EXPECT_TRUE(pass.output() != nullptr);

    cleared.output = Output::nameOnly(u8"SceneColor");
    vn::graphics::detail::PassNode::adopt(pass, std::move(cleared));
    EXPECT_EQ(pass.output(), nullptr);
}

/**
 * @brief One image declared as the output of TWO passes is reported, once per episode.
 *
 * This is the object-typed twin of the two-producers-under-one-name case: both passes write the
 * SAME addressable image, so whichever runs last silently overwrites what the other promised and a
 * consumer got an image nobody wired it to. Each pass on its own is valid, so nothing else can see
 * it — and because the image is where the hand-off lives, it is visible from the declarations alone
 * (design §14.4), not only at run time.
 */
TEST(RenderEngineTest, ImageDeclaredAsOutputByTwoPassesIsReportedOnce)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto image = vn::make_shared<ImageRef>(u8"GBuffer.color");

    // No output NAMES are declared, so the name registry stays silent: the single message can only
    // come from the image declarations (the two rules must not double-report one mistake).
    const auto make_producer = [&camera, &image](const vn::String& name, sptr<RenderTarget> target) {
        PassDesc desc;
        desc.name        = name;
        desc.camera = camera;
        desc.target = Target::explicitTarget(std::move(target));
        desc.output = Output::oneImage(image);
        return desc;
    };
    const PassDesc first_desc  = make_producer(u8"first", vn::make_shared<RenderTarget>());
    const PassDesc second_desc = make_producer(u8"second", vn::make_shared<RenderTarget>());
    const auto      first      = vn::test::applyPassForTest(engine, first_desc, -2);
    const auto      second     = vn::test::applyPassForTest(engine, second_desc, -1);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"GBuffer.color"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"first"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"second"), vn::String::npos);

    // The same collision next frame is the SAME episode: not one message per frame.
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // One producer leaves: the collision is over, and what is left is the promise of an UNBOUND image - which
    // the same compile sees and now says out loud. (The old episode bookkeeping could not: it marked the image
    // as "already accounted for" in the frame that reported the COLLISION, so the declaration stayed silent
    // afterwards even though nothing had ever been said about it. In the compile, an episode is what was
    // actually reported, so a problem that was never spoken about is not treated as one that was.)
    vn::test::removePassForTest(engine, second.get());
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);
    ASSERT_EQ(received.size(), 2u);
    EXPECT_NE(received[1].message.find(u8"not bound to a target"), vn::String::npos);
    EXPECT_NE(received[1].message.find(u8"first"), vn::String::npos);

    // The collision coming back is reported again (the episode re-arms), and it takes the place of the
    // unbound-promise message: one image, one message, whichever of the two rules speaks for it.
    (void)vn::test::applyPassForTest(engine, second_desc, -1);
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 3u);
    EXPECT_EQ(received.size(), 3u);
    EXPECT_NE(received[2].message.find(u8"declared as the output of two passes"), vn::String::npos);

    // Two passes declaring the SAME object are one role, not a collision: only a second, DIFFERENT
    // pass on the image is. The same pass cannot collide with itself.
    vn::test::removePassForTest(engine, first.get());
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 4u) << "the remaining promise is about an unbound image, and says so";
    ASSERT_EQ(received.size(), 4u);
    EXPECT_NE(received[3].message.find(u8"not bound to a target"), vn::String::npos);
    EXPECT_NE(received[3].message.find(u8"second"), vn::String::npos);
}

/**
 * @brief Two DIFFERENT ImageRefs that turn out to be one image are a collision too.
 *
 * The identity of an image is its ADDRESS (target + attachment), not the object the host happened
 * to declare it with: a pipeline assembled from two references to the same attachment has two
 * producers for one image, and whoever runs last silently wins — exactly the case the name-based
 * check used to catch and the object-based one could not. The message names both declarations, so a
 * reader can see WHY they are the same image.
 */
TEST(RenderEngineTest, TwoImageRefsOfOneAttachmentAreReportedOnce)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);

    // Two independent declarations of the SAME attachment (nothing shares the object).
    auto declared_by_first  = vn::make_shared<ImageRef>(u8"GBuffer.albedo");
    auto declared_by_second = vn::make_shared<ImageRef>(u8"albedo_copy");
    declared_by_first->bind(target, 0);
    declared_by_second->bind(target, 0);

    const auto make_producer = [&camera, &target](const vn::String& name, sptr<ImageRef> image) {
        PassDesc desc;
        desc.name   = name;
        desc.camera = camera;
        desc.target = Target::explicitTarget(target);
        desc.output = Output::oneImage(std::move(image));
        return desc;
    };
    const PassDesc first_desc  = make_producer(u8"first", declared_by_first);
    const PassDesc second_desc = make_producer(u8"second", declared_by_second);
    const auto      first      = vn::test::applyPassForTest(engine, first_desc, -2);
    const auto      second     = vn::test::applyPassForTest(engine, second_desc, -1);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    // Both declarations are named: the point of the report is that they are one image.
    EXPECT_NE(received[0].message.find(u8"GBuffer.albedo"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"albedo_copy"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"first"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"second"), vn::String::npos);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // One producer leaves: the image has a single writer again, so the episode re-arms...
    vn::test::removePassForTest(engine, second.get());
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // ...and the collision coming back is reported again.
    (void)vn::test::applyPassForTest(engine, second_desc, -1);
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);
    EXPECT_EQ(received.size(), 2u);
}

/**
 * @brief Two images of ONE target with different attachments are not a collision.
 *
 * A pass binds ALL of its target's attachments, so several passes may write one target with
 * different declared images — an MRT pass hands out several images at once, and the deferred
 * pipeline renders two passes into `composite` (light and transparent). Keying the check on the
 * target alone would report that legitimate pipeline.
 */
TEST(RenderEngineTest, TwoImagesOfOneTargetWithDifferentAttachmentsAreNotACollision)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachColor(RenderTarget::ColorFormat::RGBA16F);

    auto albedo = vn::make_shared<ImageRef>(u8"GBuffer.albedo");
    auto normal = vn::make_shared<ImageRef>(u8"GBuffer.normal");
    albedo->bind(target, 0);
    normal->bind(target, 1);

    const auto make_pass = [&camera, &target](const vn::String& name, sptr<ImageRef> image) {
        PassDesc desc;
        desc.name   = name;
        desc.camera = camera;
        desc.target = Target::explicitTarget(target);
        desc.output = Output::oneImage(std::move(image));
        return desc;
    };
    (void)vn::test::applyPassForTest(engine, make_pass(u8"gbuffer", albedo), -2);
    (void)vn::test::applyPassForTest(engine, make_pass(u8"light", normal), -1);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_TRUE(received.empty());
}

/**
 * @brief Two DIFFERENT unbound images declared as outputs are not one collision.
 *
 * An unbound image has no address, so the declared object is the only identity that exists — and two
 * distinct objects are two distinct images as far as anyone can tell: nothing claims one image
 * twice. Each of them IS reported for being unbound (an unbound declaration cannot be delivered, and
 * the promise cannot be checked — see AnUnboundDeclaredImageIsReportedAtWiringTime); what is pinned
 * here is that the two are not treated as ONE image, which a collapsed identity would make them.
 * The same object declared twice IS a collision (see
 * ImageDeclaredAsOutputByTwoPassesIsReportedOnce).
 */
TEST(RenderEngineTest, TwoDistinctUnboundImagesAreNotACollision)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    const auto make_pass = [&camera](const vn::String& name, sptr<ImageRef> image) {
        PassDesc desc;
        desc.name   = name;
        desc.camera = camera;
        desc.target = Target::explicitTarget(vn::make_shared<RenderTarget>());
        desc.output = Output::oneImage(std::move(image));
        return desc;
    };
    (void)vn::test::applyPassForTest(engine, make_pass(u8"first", vn::make_shared<ImageRef>(u8"not_bound_yet")), -2);
    (void)vn::test::applyPassForTest(engine, make_pass(u8"second", vn::make_shared<ImageRef>(u8"also_not_bound")), -1);

    engine->frame();

    // One report per unbound image, neither of them about claiming an image: a collapsed identity
    // ("any unbound image") would make the two collide and say so instead.
    ASSERT_EQ(received.size(), 2u);
    for (const auto& diagnostic : received) {
        EXPECT_EQ(diagnostic.category, DiagnosticCategory::ContentSkipped);
        EXPECT_NE(diagnostic.message.as_std_str().find("not bound to a target"), std::string::npos);
        EXPECT_EQ(diagnostic.message.as_std_str().find("claim"), std::string::npos);
    }
    // The two messages are about their own image (each names its own label).
    EXPECT_NE(received[0].message.as_std_str(), received[1].message.as_std_str());
}

/**
 * @brief A declared input image NOBODY produces is reported, once per episode.
 *
 * The wiring is the engine's job: it can see that no pass declares the image, so the consumer can
 * never be filled — and each pass on its own is perfectly valid, so nothing else can. This is the
 * structural half of D37 brought forward to wiring time (design §14.4): the name-based counterpart
 * of the same fact can only be judged once a frame has run, because a name resolves per frame.
 */
TEST(RenderEngineTest, DeclaredInputImageWithoutProducerIsReportedOnce)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto source = vn::make_shared<RenderTarget>();
    source->setName(u8"gbuffer");
    source->attachColor(RenderTarget::ColorFormat::RGBA8);
    auto image = vn::make_shared<ImageRef>(u8"GBuffer.albedo");
    image->bind(source, 0);

    PassDesc consumer_desc;
    consumer_desc.name = u8"light";
    consumer_desc.kind = DrawKind::Fullscreen;
    consumer_desc.camera = camera;
    // A drawable FullscreenPass names its program (see FullscreenPass): this test is about the wiring, so the
    // pass has to be valid apart from the one thing under test.
    consumer_desc.program = vn::graphics::fullscreenCopyProgram();
    consumer_desc.inputs.push_back(ImageInput::byImage(image));
    (void)vn::test::applyPassForTest(engine, std::move(consumer_desc), 0);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"light"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"GBuffer.albedo"), vn::String::npos);

    // Still nobody: reported once, not once per frame.
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // A producer appears BEFORE the consumer, drawing into the very target it promises: the wire is
    // whole, so nothing more to say.
    PassDesc producer_desc;
    producer_desc.name         = u8"gbuffer";
    producer_desc.camera       = camera;
    producer_desc.content      = vn::test::emptySceneForTest(); // a pass with no content announces nothing, so it writes nothing
    producer_desc.target       = Target::explicitTarget(source);
    producer_desc.output       = Output::oneImage(image);
    const auto producer        = vn::test::applyPassForTest(engine, std::move(producer_desc), -1);
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // The producer leaves again: the same problem, so it is reported again.
    vn::test::removePassForTest(engine, producer.get());
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);
    EXPECT_EQ(received.size(), 2u);
}

/**
 * @brief A producer registered AFTER its consumer is reported: the image is a frame behind.
 *
 * The pass will draw from an image that is filled later in the same frame, so it samples what was
 * there last time (or nothing). Only the engine can see the registration order of a declaration
 * pair, and the fix (register the producer first, or lower its order) is not something a reader of
 * either pass can infer.
 */
TEST(RenderEngineTest, AProducerRegisteredLaterIsScheduledFirstAndAWholeMissingProducerIsReported)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto source = vn::make_shared<RenderTarget>();
    source->setName(u8"gbuffer");
    source->attachColor(RenderTarget::ColorFormat::RGBA8);
    auto image = vn::make_shared<ImageRef>(u8"GBuffer.albedo");
    image->bind(source, 0);

    PassDesc consumer_desc;
    consumer_desc.name    = u8"light";
    consumer_desc.kind    = DrawKind::Fullscreen;
    consumer_desc.camera  = camera;
    // A drawable FullscreenPass names its program (see FullscreenPass): this test is about the wiring, so the
    // pass has to be valid apart from the one thing under test.
    consumer_desc.program = vn::graphics::fullscreenCopyProgram();
    consumer_desc.inputs.push_back(ImageInput::byImage(image));
    (void)vn::test::applyPassForTest(engine, std::move(consumer_desc), 0);

    // Registered AFTER the consumer (higher order), drawing into the target it promises.
    PassDesc producer_desc;
    producer_desc.name         = u8"gbuffer";
    producer_desc.camera       = camera;
    producer_desc.content      = vn::test::emptySceneForTest();
    producer_desc.target       = Target::explicitTarget(source);
    producer_desc.output       = Output::oneImage(image);
    const auto producer        = vn::test::applyPassForTest(engine, std::move(producer_desc), 5);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u) << "registration order is not execution order: the scheduler runs the producer first";
    EXPECT_TRUE(received.empty());

    // Removing the producer leaves the image with NO writer at all: that is a wiring problem, said once.
    vn::test::removePassForTest(engine, producer.get());
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"light"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"GBuffer.albedo"), vn::String::npos);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u) << "the same missing writer is one episode, not one per frame";
}

/**
 * @brief A pass that reads the target it draws into is left to the backend, not reported twice.
 *
 * Reading what you are writing is the feedback pattern: whether the actual draw call is a feedback
 * loop depends on the layouts the backend manages, and it rejects source == destination with its own
 * report. The engine's two layers (wiring and frame) stay quiet about it, so one mistake is stated
 * once — by the layer that can judge it.
 */
TEST(RenderEngineTest, PassReadingTheTargetItDrawsIntoIsLeftToTheBackend)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto target = vn::make_shared<RenderTarget>();
    target->setName(u8"frame");
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    auto image = vn::make_shared<ImageRef>(u8"frame");
    image->bind(target, 0);

    PassDesc pass_desc;
    pass_desc.name         = u8"overlay";
    pass_desc.kind         = DrawKind::Fullscreen;
    pass_desc.camera       = camera;
    // A drawable FullscreenPass names its program (see FullscreenPass): this test is about the wiring, so the
    // pass has to be valid apart from the one thing under test.
    pass_desc.program      = vn::graphics::fullscreenCopyProgram();
    pass_desc.target       = Target::explicitTarget(target); // it draws into the very target it reads
    pass_desc.output       = Output::oneImage(image);
    pass_desc.inputs.push_back(ImageInput::byImage(image));
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_TRUE(received.empty());
}

/**
 * @brief A surface size announced BEFORE initialize reaches the backend once it can honour it.
 *
 * A host knows its surface size before it has a backend to tell (it sizes its widget first), and the
 * engine used to drop that announcement: the backend was only ever told about resizes that happened
 * after initialization, so the first frames ran at the backend's default size. The AREA now owns the
 * announcement (RenderArea::resize is the one spelling - see RenderEngine, which keeps no size of
 * its own): it records the numbers in the frame context (which the passes lay themselves out on) and
 * hands them over as soon as initialization succeeded.
 */
TEST(RenderEngineTest, TheAreasSizeAnnouncedBeforeInitializeReachesTheBackend)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    auto area = engine->createArea(engine);

    // Announced first: the backend does not exist yet as far as the size is concerned.
    area->resize(800, 600);
    EXPECT_EQ(backend->surface_half.resize_calls, 0);
    EXPECT_EQ(engine->areaWidth(), 800);
    EXPECT_EQ(engine->areaHeight(), 600);

    // The size is recorded by the area and READ by the frame's layout; the WINDOW half is the frame's own call, made
    // at its head (design 2.12) - so initialize() itself hands nothing over and no frame has run yet.
    ASSERT_TRUE(engine->initialize());
    EXPECT_EQ(backend->surface_half.resize_calls, 0);

    engine->frame();
    EXPECT_EQ(backend->surface_half.resize_calls, 1);
    EXPECT_EQ(backend->surface_half.last_surface_width, 800);
    EXPECT_EQ(backend->surface_half.last_surface_height, 600);

    // A LATER announcement reaches the target at the NEXT frame, and two of them between two frames cost one resize:
    // the number that travels is the one the frame is laid out on, not a queue of every size a host ever reported.
    area->resize(1024, 768);
    EXPECT_EQ(backend->surface_half.resize_calls, 1) << "a host may resize while a frame runs: nothing waits on the device";
    EXPECT_EQ(engine->areaWidth(), 1024) << "the layout the next frame reads is already the new number";
    area->resize(1280, 720);
    engine->frame();
    EXPECT_EQ(backend->surface_half.resize_calls, 2) << "one resize for the frame, carrying the size it was built on";
    EXPECT_EQ(backend->surface_half.last_surface_width, 1280);
    EXPECT_EQ(backend->surface_half.last_surface_height, 720);

    // And a frame that does not change the size pays nothing: the window half is a device wait, not a per-frame tax.
    engine->frame();
    EXPECT_EQ(backend->surface_half.resize_calls, 2);
}

/**
 * @brief A size announced before initialize is not invented when nobody ever announced one.
 *
 * The frame starts at 0x0 (no announcement), and handing a 0-sized surface to the backend would be
 * worse than saying nothing: the backend keeps whatever default its surface has.
 */
TEST(RenderEngineTest, NoSurfaceSizeAnnouncementIsNotForwarded)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    auto area = engine->createArea(engine);

    ASSERT_TRUE(engine->initialize());
    EXPECT_EQ(backend->surface_half.resize_calls, 0);

    // A non-positive announcement is ignored (the engine does not record it either).
    area->resize(0, 0);
    EXPECT_EQ(backend->surface_half.resize_calls, 0);
    EXPECT_EQ(engine->areaWidth(), 0);
}

/**
 * @brief A whole-target promise answers a fine (one attachment) read of that target.
 *
 * The two declaration layers meet at the identity: an MRT producer promises the target (one line,
 * shape-agnostic — a pass filling a target writes ALL its attachments in one render scope), and a PiP
 * that samples attachment 3 of it declares exactly that one image. Neither side has to know how many
 * attachments the other wrote.
 */
TEST(RenderEngineTest, WholeTargetPromiseSatisfiesAFineImageRead)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto gbuffer = vn::make_shared<RenderTarget>();
    gbuffer->setName(u8"gbuffer");
    gbuffer->attachColor(RenderTarget::ColorFormat::RGBA8);
    gbuffer->attachColor(RenderTarget::ColorFormat::RGBA16F);
    gbuffer->attachColor(RenderTarget::ColorFormat::RGBA16F);

    // Producer: fills the target and promises the whole of it.
    PassDesc producer_desc;
    producer_desc.name                = u8"gbuffer_pass";
    producer_desc.camera              = camera;
    producer_desc.content             = vn::test::emptySceneForTest();
    producer_desc.target              = Target::explicitTarget(gbuffer);
    producer_desc.output              = Output::wholeTarget();
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -3);

    // Consumer: the one image it samples (attachment 2), declared at its own grain.
    auto sampled = vn::make_shared<ImageRef>(u8"GBuffer.position");
    sampled->bind(gbuffer, 2);
    PassDesc consumer_desc;
    consumer_desc.name    = u8"preview";
    consumer_desc.kind    = DrawKind::Fullscreen;
    consumer_desc.camera  = camera;
    // A drawable FullscreenPass names its program (see FullscreenPass): this test is about the wiring, so the
    // pass has to be valid apart from the one thing under test.
    consumer_desc.program = vn::graphics::fullscreenCopyProgram();
    consumer_desc.inputs.push_back(ImageInput::byImage(sampled));
    (void)vn::test::applyPassForTest(engine, std::move(consumer_desc), 10);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_TRUE(received.empty());
}

/**
 * @brief Reading a whole target nobody writes is reported: the unit really consumed is the target.
 *
 * A fullscreen program receives every colour attachment of its source, so it declares the target —
 * and if no pass renders into it, the program has nothing to read. One declaration, one report,
 * however many attachments the target has.
 */
TEST(RenderEngineTest, WholeTargetReadWithoutAnyWriterIsReported)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto orphan = vn::make_shared<RenderTarget>();
    orphan->setName(u8"never_written");
    orphan->attachColor(RenderTarget::ColorFormat::RGBA8);

    PassDesc light_desc;
    light_desc.name          = u8"deferred_lighting";
    light_desc.kind          = DrawKind::Fullscreen;
    light_desc.camera        = camera;
    // A drawable FullscreenPass names its program (see FullscreenPass): this test is about the wiring, so the
    // pass has to be valid apart from the one thing under test.
    light_desc.program       = vn::graphics::fullscreenCopyProgram();
    light_desc.inputs        = { ImageInput::byTarget(orphan) };
    (void)vn::test::applyPassForTest(engine, std::move(light_desc), 0);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"deferred_lighting"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"never_written"), vn::String::npos);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // A writer appears (it fills the target; no promise needed): the read is answered.
    PassDesc producer_desc;
    producer_desc.name    = u8"fill";
    producer_desc.camera  = camera;
    producer_desc.content = vn::test::emptySceneForTest();
    producer_desc.target  = Target::explicitTarget(orphan);
    const auto producer   = vn::test::applyPassForTest(engine, std::move(producer_desc), -1);
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // The writer leaves: reported again.
    vn::test::removePassForTest(engine, producer.get());
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);
}

/**
 * @brief The depth of a target is a DIFFERENT image from its colour attachment 0.
 *
 * The fullscreen-program path samples a depth buffer to reconstruct positions, and a depth read has
 * to be answered by a target that actually has one: a program asking for the depth of a colour-only
 * target reads nothing, which is a wiring mistake the fine (ImageRef) form can now state — the
 * coarse form cannot, because "the target" does not say which of its images is wanted.
 */
TEST(RenderEngineTest, DepthReadIsReportedWhenTheTargetHasNoDepth)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto color_only = vn::make_shared<RenderTarget>();
    color_only->setName(u8"composite");
    color_only->attachColor(RenderTarget::ColorFormat::RGBA8);

    PassDesc producer_desc;
    producer_desc.name    = u8"light";
    producer_desc.camera  = camera;
    producer_desc.content = vn::test::emptySceneForTest();
    producer_desc.target  = Target::explicitTarget(color_only); // fills the target, but it has no depth
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -1);

    auto depth_image = vn::make_shared<ImageRef>(u8"Composite.depth", ImageRef::Kind::Depth);
    depth_image->bind(color_only, 0);
    PassDesc consumer_desc;
    consumer_desc.name    = u8"reconstruct";
    consumer_desc.kind    = DrawKind::Fullscreen;
    consumer_desc.camera  = camera;
    // A drawable FullscreenPass names its program (see FullscreenPass): this test is about the wiring, so the
    // pass has to be valid apart from the one thing under test.
    consumer_desc.program = vn::graphics::fullscreenCopyProgram();
    consumer_desc.inputs.push_back(ImageInput::byImage(depth_image));
    (void)vn::test::applyPassForTest(engine, std::move(consumer_desc), 1);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"Composite.depth"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"composite"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"depth"), vn::String::npos);
}

/**
 * @brief A declared image nobody bound to a target is reported at wiring time.
 *
 * An unbound ImageRef has no address, so nothing can be delivered through it: resolveDeclaredImage()
 * returns null and says nothing (its comment says the wiring check reports the declaration — this test
 * is what makes that true). It also silently disables the promise check, which compares the promised
 * target with the one the pass renders into and has nothing to compare while the image is unbound.
 * One report per IMAGE, because a producer and its consumers share the same unbound object.
 */
TEST(RenderEngineTest, AnUnboundDeclaredImageIsReportedAtWiringTime)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);

    auto unbound = vn::make_shared<ImageRef>(u8"SceneColor");

    PassDesc producer_desc;
    producer_desc.name         = u8"scene";
    producer_desc.camera       = camera;
    producer_desc.content      = vn::test::emptySceneForTest();
    producer_desc.target       = Target::explicitTarget(target);
    producer_desc.output       = Output::oneImage(unbound); // declared, but never bound to that target
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -1);

    PassDesc consumer_desc;
    consumer_desc.name    = u8"present";
    consumer_desc.kind    = DrawKind::Fullscreen;
    consumer_desc.camera  = camera;
    consumer_desc.program = vn::graphics::fullscreenCopyProgram();
    consumer_desc.inputs.push_back(ImageInput::byImage(unbound));
    (void)vn::test::applyPassForTest(engine, std::move(consumer_desc), 1);

    const int draws_before = backend->program_draws;
    engine->frame();
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"SceneColor"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"bind"), vn::String::npos);
    // What the report describes is what happens: the consumer resolves nothing and draws nothing.
    EXPECT_EQ(backend->program_draws - draws_before, 0);

    // Same problem next frame: one episode, one message (the runtime path stays silent about it).
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // Binding the image wires the wire: the report stops and the consumer samples the target.
    unbound->bind(target, 0);
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    EXPECT_EQ(backend->program_draws - draws_before, 1);
    EXPECT_EQ(backend->last_program_source, target.get());
}

/**
 * @brief A FullscreenPass with no program is reported and draws nothing — and a depth-only declaration
 *        is no longer a problem at all.
 *
 * A FullscreenPass has no implicit shading: the program it names IS its picture, so a pass with none
 * draws nothing, and the engine says so once per episode (the fix is one line).
 *
 * The rule this test replaced belonged to the deleted copy path: a program-less pass could only
 * sample ONE COLOUR attachment, so declaring just the depth was a mistake it had to report. With a
 * program named, what the pass can sample is the source's ABI (binding i = attachment i), so the
 * same declaration is simply fine — which is the half of the rule worth pinning, because it is the
 * half that would go unnoticed if the old check were kept around.
 */
TEST(RenderEngineTest, FullscreenPassWithoutAProgramIsReportedAndDrawsNothing)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    // A producer that fills a target with a colour attachment AND depth: the declaration below is
    // fine, the missing program is the only problem.
    auto target = vn::make_shared<RenderTarget>();
    target->setName(u8"composite");
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    PassDesc producer_desc;
    producer_desc.name    = u8"light";
    producer_desc.camera  = camera;
    producer_desc.content = vn::test::emptySceneForTest();
    producer_desc.target  = Target::explicitTarget(target);
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -1);

    auto depth_image = vn::make_shared<ImageRef>(u8"Composite.depth", ImageRef::Kind::Depth);
    depth_image->bind(target, 0);
    PassDesc consumer_desc;
    consumer_desc.name   = u8"reconstruct";
    consumer_desc.kind   = DrawKind::Fullscreen;
    consumer_desc.camera = camera;
    consumer_desc.inputs.push_back(ImageInput::byImage(depth_image));
    const auto consumer  = vn::test::applyPassForTest(engine, std::move(consumer_desc), 1);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_EQ(received[0].subject, String(u8"reconstruct")) << "the diagnostic names the pass it is about, field and sentence";
    EXPECT_NE(received[0].message.find(u8"reconstruct"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"program"), vn::String::npos);
    // It resolved its source and still drew nothing: "no program" is not "no input".
    EXPECT_EQ(consumer->sourceTarget(), target.get());
    EXPECT_EQ(backend->program_draws, 0);

    // Same problem next frame: one episode, one message.
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    EXPECT_EQ(backend->program_draws, 0);

    // Naming a program ends the episode, and the pass draws — depth-only declaration and all, which is
    // what the deleted "a full-screen pass cannot sample that" rule used to refuse.
    auto program = vn::graphics::fullscreenCopyProgram();
    vn::test::updatePassForTest(engine, consumer, [&program](PassDesc& stated) { stated.program = program; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    EXPECT_EQ(backend->program_draws, 1);
    EXPECT_EQ(backend->last_program_source, target.get());
    EXPECT_EQ(backend->last_program, program->description());
}

/**
 * @brief Colour attachment 0 and the depth of one target are NOT the same image.
 *
 * In a naive "index into the target" model both are attachment 0, so two passes promising one each
 * would look like a collision; they are different images (a program samples one or the other), which
 * is why the identity carries the kind. A promise of the depth and a promise of colour 0 must coexist.
 */
TEST(RenderEngineTest, DepthAndColorAttachmentZeroAreDistinctImages)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto target = vn::make_shared<RenderTarget>();
    target->setName(u8"composed");
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);

    auto depth_image = vn::make_shared<ImageRef>(u8"composed.depth", ImageRef::Kind::Depth);
    depth_image->bind(target, 0);
    auto color_image = vn::make_shared<ImageRef>(u8"composed.color");
    color_image->bind(target, 0);

    PassDesc depths_desc;
    depths_desc.name         = u8"depth_owner";
    depths_desc.camera       = camera;
    depths_desc.target       = Target::explicitTarget(target);
    depths_desc.output       = Output::oneImage(depth_image);

    PassDesc colors_desc;
    colors_desc.name         = u8"color_owner";
    colors_desc.camera       = camera;
    colors_desc.target       = Target::explicitTarget(target); // a promise has to be about what the pass writes
    colors_desc.output       = Output::oneImage(color_image);
    (void)vn::test::applyPassForTest(engine, std::move(depths_desc), 0);
    (void)vn::test::applyPassForTest(engine, std::move(colors_desc), 1);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_TRUE(received.empty());
}

/**
 * @brief Two passes promising the SAME image, one of them as a whole target, are reported.
 *
 * A promise is a claim about whose content a consumer gets; two claims on one image mean whoever runs
 * last wins silently. A whole-target promise covers each of the target's images, so it collides with
 * a fine promise of any one of them — the comparison is per image, not per declaration.
 */
TEST(RenderEngineTest, WholeTargetPromiseCollidingWithAFineOneIsReported)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto shared = vn::make_shared<RenderTarget>();
    shared->setName(u8"shared");
    shared->attachColor(RenderTarget::ColorFormat::RGBA8);

    auto promised_one = vn::make_shared<ImageRef>(u8"shared.color0");
    promised_one->bind(shared, 0);

    PassDesc fine_desc;
    fine_desc.name         = u8"fine_owner";
    fine_desc.camera       = camera;
    fine_desc.target       = Target::explicitTarget(shared);
    fine_desc.output       = Output::oneImage(promised_one);

    PassDesc whole_desc;
    whole_desc.name                = u8"whole_owner";
    whole_desc.camera              = camera;
    whole_desc.target              = Target::explicitTarget(shared);
    whole_desc.output              = Output::wholeTarget();
    (void)vn::test::applyPassForTest(engine, std::move(fine_desc), 0);
    (void)vn::test::applyPassForTest(engine, std::move(whole_desc), 1);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"fine_owner"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"whole_owner"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"shared"), vn::String::npos);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
}

/**
 * @brief A declared input image drives WHICH attachment the pass samples (no host-set index).
 *
 * The wire says "attachment 2 of the G-buffer" — which TARGET the pass reads — while the program says
 * which ATTACHMENT of it (its sampler binding, see BuiltinShaders::fullscreenCopyProgram): the declaration
 * carries the target + image, the program carries the binding, and neither restates the other.
 */
TEST(RenderEngineTest, DeclaredImageDecidesWhichAttachmentIsSampled)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto source = vn::make_shared<RenderTarget>();
    source->setName(u8"gbuffer");
    source->attachColor(RenderTarget::ColorFormat::RGBA8);
    source->attachColor(RenderTarget::ColorFormat::RGBA16F);
    source->attachColor(RenderTarget::ColorFormat::RGBA16F);

    PassDesc producer_desc;
    producer_desc.name                = u8"gbuffer_pass";
    producer_desc.camera              = camera;
    producer_desc.content             = vn::test::emptySceneForTest();
    producer_desc.target              = Target::explicitTarget(source);
    producer_desc.output              = Output::wholeTarget();
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -3);

    // Declares the third image and NOTHING else: no input name, no pass-side index. The DECLARATION
    // carries which target (and which image of it the host means); the PROGRAM carries which attachment
    // it reads, because in the fullscreen ABI that IS the sampler binding.
    auto sampled = vn::make_shared<ImageRef>(u8"GBuffer.emissive");
    sampled->bind(source, 2);
    PassDesc preview_desc;
    preview_desc.name    = u8"preview";
    preview_desc.kind    = DrawKind::Fullscreen;
    preview_desc.camera  = camera;
    preview_desc.program = vn::graphics::fullscreenCopyProgram(2);
    preview_desc.inputs.push_back(ImageInput::byImage(sampled));
    const auto preview   = vn::test::applyPassForTest(engine, std::move(preview_desc), 10);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_EQ(preview->sourceTarget(), source.get());
    EXPECT_EQ(backend->last_program_source, source.get());
}

/**
 * @brief A coarse declaration (a whole target) plus the program's binding names the attachment.
 *
 * A coarse declaration says "the whole of this target" (the unit the program path consumes); with the
 * copy path gone there is no pass-side attachment index any more, and none is needed: the program's
 * sampler binding says which attachment it reads (fullscreenCopyProgram(1) reads attachment 1), and the
 * source has to provide it.
 */
TEST(RenderEngineTest, CoarseDeclarationAndTheProgramsBindingPickTheAttachment)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto baked = vn::make_shared<RenderTarget>();
    baked->setName(u8"baked");
    baked->attachColor(RenderTarget::ColorFormat::RGBA8);
    baked->attachColor(RenderTarget::ColorFormat::RGBA8);

    PassDesc producer_desc;
    producer_desc.name    = u8"bake";
    producer_desc.camera  = camera;
    producer_desc.content = vn::test::emptySceneForTest();
    producer_desc.target  = Target::explicitTarget(baked);
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -1);

    PassDesc pip_desc;
    pip_desc.name          = u8"pip";
    pip_desc.kind          = DrawKind::Fullscreen;
    pip_desc.camera        = camera;
    pip_desc.program       = vn::graphics::fullscreenCopyProgram(1);
    pip_desc.inputs        = { ImageInput::byTarget(baked) };
    const auto pip         = vn::test::applyPassForTest(engine, std::move(pip_desc), 100);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_EQ(pip->sourceTarget(), baked.get());
    EXPECT_EQ(backend->last_program_source, baked.get());
}

/**
 * @brief A declared input whose producer did not RUN this frame is reported, once per episode.
 *
 * The wiring check is declaration-only (a disabled producer still declares its wire — toggling a pass
 * off is not a wiring mistake), so only the frame knows that nothing filled the image. This is the
 * runtime half of D37, and it is what a consumer that "draws nothing" needs to be told.
 */
TEST(RenderEngineTest, DeclaredInputNotProducedThisFrameIsReportedOnce)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto source = vn::make_shared<RenderTarget>();
    source->setName(u8"gbuffer");
    source->attachColor(RenderTarget::ColorFormat::RGBA8);

    PassDesc producer_desc;
    producer_desc.name                = u8"gbuffer_pass";
    producer_desc.camera              = camera;
    producer_desc.content             = vn::test::emptySceneForTest();
    producer_desc.target              = Target::explicitTarget(source);
    producer_desc.output              = Output::wholeTarget();
    const auto producer               = vn::test::applyPassForTest(engine, std::move(producer_desc), -3);

    auto sampled = vn::make_shared<ImageRef>(u8"GBuffer.albedo");
    sampled->bind(source, 0);
    PassDesc preview_desc;
    preview_desc.name    = u8"preview";
    preview_desc.kind    = DrawKind::Fullscreen;
    preview_desc.camera  = camera;
    preview_desc.program = vn::graphics::fullscreenCopyProgram();
    preview_desc.inputs.push_back(ImageInput::byImage(sampled));
    (void)vn::test::applyPassForTest(engine, std::move(preview_desc), 10);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u); // wired and produced: silent
    const int draws_before_pause = backend->program_draws;

    // The producer is paused (a legitimate runtime toggle, not a wiring mistake).
    vn::test::updatePassForTest(engine, producer, [](PassDesc& stated) { stated.enabled = false; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"preview"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"GBuffer.albedo"), vn::String::npos);
    EXPECT_EQ(backend->program_draws, draws_before_pause); // nothing to draw from

    // Still paused: one message for this episode, not one per frame.
    engine->frame();
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // It runs again, and breaks again later: a new episode, reported again.
    vn::test::updatePassForTest(engine, producer, [](PassDesc& stated) { stated.enabled = true; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    vn::test::updatePassForTest(engine, producer, [](PassDesc& stated) { stated.enabled = false; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);
}

/**
 * @brief A pass declaring both a name and an object resolves the wire ONCE.
 *
 * Names are the sugar over the declarations (design §14.3): a pass that states the same wire twice
 * must not get two entries (and must not be resolved twice), or "the first non-null input" would
 * depend on which layer the engine happened to consult first.
 */
TEST(RenderEngineTest, NameAndObjectDeclarationResolveTheWireOnce)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto source = vn::make_shared<RenderTarget>();
    source->setName(u8"gbuffer");
    source->attachColor(RenderTarget::ColorFormat::RGBA8);

    PassDesc producer_desc;
    producer_desc.name                = u8"gbuffer_pass";
    producer_desc.camera              = camera;
    producer_desc.content             = vn::test::emptySceneForTest();
    producer_desc.target              = Target::explicitTarget(source);
    producer_desc.output              = Output::wholeTarget(u8"GBuffer");
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -3);

    auto sampled = vn::make_shared<ImageRef>(u8"GBuffer.albedo");
    sampled->bind(source, 0);
    PassDesc preview_desc;
    preview_desc.name        = u8"preview";
    preview_desc.kind        = DrawKind::Fullscreen;
    preview_desc.camera      = camera;
    preview_desc.program     = vn::graphics::fullscreenCopyProgram();
    // ONE declaration: the image the sampler binding reads (a name next to it would be a second statement of
    // the same wire, which is what the one-list rule removes).
    preview_desc.inputs      = { ImageInput::byImage(sampled) };
    const auto preview       = vn::test::applyPassForTest(engine, std::move(preview_desc), 10);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_EQ(preview->sourceTarget(), source.get());
    EXPECT_EQ(backend->last_program_source, source.get());
}

/**
 * @brief A promise about a target the pass does not write is reported.
 *
 * A promise is a claim about the content a consumer gets ("this image is mine to hand out"), so it has
 * to be about what the pass draws into: promising a target the pass never writes is a claim about
 * nothing, and it makes the collision report fire on wires that do not exist. Both declaration layers
 * are checked (the whole target and the single image).
 */
TEST(RenderEngineTest, PromiseAboutATargetThePassDoesNotWriteIsReported)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto drawn_into = vn::make_shared<RenderTarget>();
    drawn_into->setName(u8"drawn_into");
    drawn_into->attachColor(RenderTarget::ColorFormat::RGBA8);
    // TWO LIES A VALUE CAN EXPRESS. A whole-target claim names the target the pass draws into, so "promises one
    // target but draws into another" is unrepresentable now (see Output::Kind); what remains is a whole
    // claim on a WINDOW pass (no target to promise), and a fine image of a target the pass does not draw into.
    auto promised_fine = vn::make_shared<RenderTarget>();
    promised_fine->setName(u8"promised_fine");
    promised_fine->attachColor(RenderTarget::ColorFormat::RGBA8);

    auto fine_image = vn::make_shared<ImageRef>(u8"promised_fine.color");
    fine_image->bind(promised_fine, 0);

    PassDesc coarse_desc;
    coarse_desc.name   = u8"coarse_liar";
    coarse_desc.camera = camera;
    // No target: this pass draws into the window, so its whole-target claim promises nothing.
    coarse_desc.output = Output::wholeTarget();

    PassDesc fine_desc;
    fine_desc.name   = u8"fine_liar";
    fine_desc.camera = camera;
    fine_desc.target = Target::explicitTarget(drawn_into);
    fine_desc.output = Output::oneImage(fine_image);
    const auto coarse      = vn::test::applyPassForTest(engine, std::move(coarse_desc), 0);
    const auto fine        = vn::test::applyPassForTest(engine, std::move(fine_desc), 1);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u); // one per declaration form
    ASSERT_EQ(received.size(), 2u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"window"), vn::String::npos)
        << "the coarse claim has no target to name";
    EXPECT_EQ(received[1].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[1].message.find(u8"drawn_into"), vn::String::npos);
    EXPECT_NE(received[1].message.find(u8"promised_fine"), vn::String::npos);

    // The same broken promise next frame is the same episode: one message each, not one per frame.
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);

    // Promising what it draws into is what the rule asks for: silent.
    vn::test::updatePassForTest(engine, coarse, [&drawn_into](PassDesc& stated) { stated.target = Target::explicitTarget(drawn_into); });
    vn::test::updatePassForTest(engine, fine, [&promised_fine](PassDesc& stated) { stated.target = Target::explicitTarget(promised_fine); });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);

    // Breaking it again is a new episode: the coarse pass stops drawing into the target it claims.
    vn::test::updatePassForTest(engine, coarse, [](PassDesc& stated) { stated.target = Target{}; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 3u);
}

/**
 * @brief A host's publish() is a STANDING binding, not a per-frame publication.
 *
 * The named-output registry is cleared at the start of every frame so a pass that stopped running
 * stops publishing — that reasoning is about PASSES (their producer must run each frame). A host
 * binding has no producer to re-publish it and no per-frame hook to do it from, so wiping it makes
 * the documented capability ("this lets application code publish extra targets") unusable: the
 * binding dies before any consumer could resolve it.
 */
TEST(RenderEngineTest, HostPublishedTargetSurvivesTheFrame)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    // A target the host filled itself (an imported frame, an editor preview): no pass draws into it.
    auto external = vn::make_shared<RenderTarget>();
    external->setName(u8"external");
    external->attachColor(RenderTarget::ColorFormat::RGBA8);
    engine->publish(u8"External", external);

    // A consumer that resolves the name.
    PassDesc by_name_desc;
    by_name_desc.name        = u8"by_name";
    by_name_desc.kind        = DrawKind::Fullscreen;
    by_name_desc.camera      = camera;
    // A drawable FullscreenPass names its program (see FullscreenPass): this test is about the wiring, so the
    // pass has to be valid apart from the one thing under test.
    by_name_desc.program     = vn::graphics::fullscreenCopyProgram();
    by_name_desc.inputs      = { ImageInput::byName(u8"External") };
    (void)vn::test::applyPassForTest(engine, std::move(by_name_desc), 0);

    // A consumer that declares the image it samples (the object path checks "was it produced this
    // frame", and a host binding is available every frame).
    auto declared = vn::make_shared<ImageRef>(u8"External.color");
    declared->bind(external, 0);
    PassDesc by_object_desc;
    by_object_desc.name    = u8"by_object";
    by_object_desc.kind    = DrawKind::Fullscreen;
    by_object_desc.camera  = camera;
    by_object_desc.program = vn::graphics::fullscreenCopyProgram();
    by_object_desc.inputs.push_back(ImageInput::byImage(declared));
    (void)vn::test::applyPassForTest(engine, std::move(by_object_desc), 1);

    for (int frame_index = 0; frame_index < 3; ++frame_index) {
        engine->frame();
        EXPECT_EQ(engine->diagnosticCount(), 0u) << "frame " << frame_index;
    }
    EXPECT_EQ(engine->resolve(u8"External"), external.get());
    EXPECT_EQ(backend->last_program_source, external.get());

    // unpublish() is what ends a host binding.
    engine->unpublish(u8"External");
    EXPECT_EQ(engine->resolve(u8"External"), nullptr);
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u); // both consumers now have nothing
    EXPECT_TRUE(received.empty() || received.size() >= 2u);
}

/**
 * @brief A FullscreenPass that can never draw is reported, not left silent.
 *
 * The fullscreen program path builds the pass' view from its camera (and pushes the scene's lights
 * through that view space), so a FullscreenPass with a program and NO camera draws nothing at all
 * (FullscreenPass::execute returns before asking the backend for anything). The host would see a
 * post-process that never appears, with no reason for it — a wiring-time fact like the input-less
 * case below, and static like it: the fix is setCamera().
 */
TEST(RenderEngineTest, FullscreenPassWithAProgramAndNoCameraIsReported)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    PassDesc producer_desc;
    producer_desc.name        = u8"scene";
    producer_desc.camera      = camera;
    producer_desc.target      = Target::explicitTarget(vn::make_shared<RenderTarget>());
    producer_desc.output      = Output::nameOnly(u8"SceneColor");
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -1);

    auto        program = vn::make_shared<ShaderProgram>();
    ShaderStage stage;
    stage.type   = ShaderStageType::Fragment;
    stage.source = u8"#version 450\nvoid main() {}\n";
    program->addStage(stage);

    PassDesc light_desc;
    light_desc.name    = u8"light";
    light_desc.kind    = DrawKind::Fullscreen;
    light_desc.inputs  = { ImageInput::byName(u8"SceneColor") };
    light_desc.program = program;
    // NO camera: the program path has no view to build.
    const auto light = vn::test::applyPassForTest(engine, std::move(light_desc), 1);

    const int draws_before = backend->program_draws;
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"light"), vn::String::npos);
    EXPECT_NE(received[0].message.find(u8"camera"), vn::String::npos);
    // The report describes what actually happens: nothing was drawn through the program.
    EXPECT_EQ(backend->program_draws - draws_before, 0);

    // Same problem next frame: one episode, one message.
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // Giving it a camera ends the episode, and the pass draws.
    vn::test::updatePassForTest(engine, light, [&camera](PassDesc& stated) { stated.camera = camera; });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    EXPECT_EQ(backend->program_draws - draws_before, 1);
}

TEST(RenderEngineTest, FullscreenPassWithoutAnyInputIsReportedOnce)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);

    PassDesc consumer_desc;
    consumer_desc.name    = u8"overlay";
    consumer_desc.kind    = DrawKind::Fullscreen;
    consumer_desc.camera  = camera;
    // A drawable FullscreenPass names its program (see FullscreenPass): this test is about the wiring, so the
    // pass has to be valid apart from the one thing under test.
    consumer_desc.program = vn::graphics::fullscreenCopyProgram();
    const auto consumer   = vn::test::applyPassForTest(engine, std::move(consumer_desc), 0);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].category, DiagnosticCategory::ContentSkipped);
    EXPECT_NE(received[0].message.find(u8"overlay"), vn::String::npos);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // An input appears (a bound image with a producer registered earlier): the pass can draw, so
    // nothing more to say. The producer matters — an input image nobody produces is its own
    // report (see the declared-input-image tests below).
    auto source = vn::make_shared<RenderTarget>();
    auto image  = vn::make_shared<ImageRef>(u8"SceneColor");
    image->bind(source, 0);
    vn::test::updatePassForTest(engine, consumer, [&image](PassDesc& stated) { stated.inputs.push_back(ImageInput::byImage(image)); });

    PassDesc producer_desc;
    producer_desc.name         = u8"fill";
    producer_desc.camera       = camera;
    producer_desc.content      = vn::test::emptySceneForTest();
    producer_desc.target       = Target::explicitTarget(source);
    producer_desc.output       = Output::oneImage(image);
    (void)vn::test::applyPassForTest(engine, std::move(producer_desc), -1);
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // Its input leaves again: the same problem, so it is reported again.
    vn::test::updatePassForTest(engine, consumer, [](PassDesc& stated) { stated.inputs.clear(); });
    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 2u);
    EXPECT_EQ(received.size(), 2u);
}

/**
 * @brief A base RenderPass with no input is NOT reported: drawing nothing is what it is for.
 *
 * Only a FullscreenPass samples an input; a scene pass draws its bound content and needs no input at
 * all, so the input-less rule must not touch it (otherwise every scene pass would warn).
 */
TEST(RenderEngineTest, ScenePassWithoutInputIsNotReported)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.name   = u8"scene";
    pass_desc.camera = camera;
    pass_desc.target = Target::explicitTarget(vn::make_shared<RenderTarget>());
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_TRUE(received.empty());
}

TEST(RenderEngineTest, PublishingOneTargetUnderOneNameTwiceIsNotACollision)
{
    std::vector<RenderDiagnostic> received;
    auto                          backend = vn::make_shared<MockBackend>();
    auto                          engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    engine->setDiagnosticSink([&received](const RenderDiagnostic& diagnostic) { received.push_back(diagnostic); });
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    auto shared_target = vn::make_shared<RenderTarget>();

    const auto make_producer = [&camera, &shared_target](const vn::String& name, int order) {
        PassDesc desc;
        desc.name        = name;
        desc.camera      = camera;
        desc.target      = Target::explicitTarget(shared_target);
        desc.output      = Output::nameOnly(u8"shared");
        return std::make_pair(desc, order);
    };
    auto first  = make_producer(u8"first", -2);
    auto second = make_producer(u8"second", -1);
    (void)vn::test::applyPassForTest(engine, first.first, first.second);
    (void)vn::test::applyPassForTest(engine, second.first, second.second);

    engine->frame();
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_TRUE(received.empty());
}

// ============ Measurement recipe: what one collection costs ============

TEST(SceneTest, MeasureWhatOneCollectionCostsWithAMovingCamera)
{
    // A GATE with a generous ceiling, not a benchmark: it answers a question the cost model could not - "the demo's
    // collection is a memo hit or ~42 commands, so the cost is unmeasurable there". The printed figures are the record; the assertion is a
    // ceiling that only a structural regression (losing the memo/bake, an O(n^2) walk) can cross. The budget
    // is per drawable so it scales with the case instead of encoding one machine's absolute time:
    //   budget_us = drawables * 3 + 1000
    // Today's Debug build measures ~0.2 ms @200 and ~2.1 ms @2000, so the ceiling is ~3-4x the baseline.
    // Sanitizer builds are much slower, so they print without the timing assertion.
    //
    // Run it where the numbers matter (Release builds the walk inlined):
    //   ./build-release/bin/test_graphics --gtest_filter='*MeasureWhatOneCollectionCosts*'
    std::printf("\n"); // keep the measurements on their own lines
    for (const std::size_t drawables : { std::size_t{ 200 }, std::size_t{ 2000 } }) {
        const long long budget_us = static_cast<long long>(drawables) * 3 + 1000;

        Scene                scene;
        sptr<Group> root = setIdentityRoot(scene);
        // A grid of unit triangles five units in front of the camera: all inside the frustum, at DIFFERENT
        // distances (so the sort has real work), and small enough that the walk's culling cannot remove any.
        for (std::size_t index = 0; index < drawables; ++index) {
            const double x = static_cast<double>(index % 50U) * 0.04 - 1.0;
            const double y = static_cast<double>((index / 50U) % 50U) * 0.04 - 1.0;
            root->addChild(makeTriangleNode(Vec3d(x, y, -5.0), nullptr));
        }

        Camera camera;
        setupLookAtCamera(camera);
        // The memo lives INSIDE one content frame (see Scene::setContentFrame: a new token drops the previous
        // frame's lists), so the recipe opens one and keeps it: what is measured is the within-frame reuse -
        // exactly the question "the demo's next frame collects again, what does that cost".
        scene.setContentFrame(1);
        const auto moving = [&camera](int step) {
            // A moved EYE: the memo keys on (revision, eye, view projection), so every one of these misses.
            camera.lookAt(Vec3d(0.001 * static_cast<double>(step), 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
        };

        moving(0);
        const std::uint64_t collects_before = scene.contentCollectCount();
        const auto          warm            = scene.collectDrawItems(&camera);
        ASSERT_NE(warm, nullptr);
        const std::size_t commands = warm->size();
        EXPECT_EQ(scene.contentCollectCount(), collects_before + 1U);

        constexpr int kRepetitions = 10;
        const auto    began        = std::chrono::steady_clock::now();
        const void*   last         = nullptr;
        for (int step = 1; step <= kRepetitions; ++step) {
            moving(step);
            const auto collected = scene.collectDrawItems(&camera);
            ASSERT_NE(collected, nullptr);
            EXPECT_NE(collected.get(), warm.get()) << "a moved camera cannot reuse the shared list";
            last = collected.get();
        }
        const void* first_of_moving = last;
        const auto  moving_us       = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count() / kRepetitions;
        EXPECT_EQ(scene.contentCollectCount(), collects_before + 1U + static_cast<std::uint64_t>(kRepetitions)) << "every moved view is a real walk";

        const std::uint64_t reuses_before = scene.contentCollectReuseCount();
        const auto          still_began   = std::chrono::steady_clock::now();
        const auto          still_first   = scene.collectDrawItems(&camera);
        for (int step = 1; step < kRepetitions; ++step) {
            const auto again = scene.collectDrawItems(&camera);
            ASSERT_NE(again, nullptr);
            EXPECT_EQ(again.get(), still_first.get()) << "a still camera reuses the shared list";
        }
        const auto still_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - still_began).count() / kRepetitions;
        EXPECT_GE(scene.contentCollectReuseCount(), reuses_before + static_cast<std::uint64_t>(kRepetitions - 1)) << "a still camera is the memo's whole point";

        EXPECT_EQ(still_first->size(), commands) << "both views collect the same commands";
        EXPECT_NE(first_of_moving, nullptr);

        // THE ENGINE'S OWN PATTERN: one content frame per rendered frame, nothing changing. The memo now survives the
        // frame (it is dropped only when the GRAPH changes, see Node::announceContentChange), so this is the number a
        // steady scene really pays per frame: a memo lookup, not a walk.
        const std::uint64_t per_frame_collects = scene.contentCollectCount();
        const std::uint64_t per_frame_reuses   = scene.contentCollectReuseCount();
        const auto          frame_began        = std::chrono::steady_clock::now();
        for (int step = 1; step <= kRepetitions; ++step) {
            scene.setContentFrame(static_cast<std::uint64_t>(step) + 1U);
            const auto collected = scene.collectDrawItems(&camera);
            ASSERT_NE(collected, nullptr);
            EXPECT_EQ(collected.get(), still_first.get()) << "the same unchanged scene keeps ONE list, frame after frame";
            EXPECT_EQ(collected->size(), commands) << "the same scene and the same camera draw the same commands";
        }
        const auto frame_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - frame_began).count() / kRepetitions;
        EXPECT_EQ(scene.contentCollectCount(), per_frame_collects) << "no walk per frame while nothing changes";
        EXPECT_EQ(scene.contentCollectReuseCount(), per_frame_reuses + static_cast<std::uint64_t>(kRepetitions));

        // And an EDIT is what buys a new walk: one node setter, one announcement, one fresh list.
        sptr<Group> moved = setIdentityRoot(scene);
        scene.setContentFrame(static_cast<std::uint64_t>(kRepetitions) + 2U);
        root->children().front()->setOpacity(0.5f);
        const auto after_edit = scene.collectDrawItems(&camera);
        ASSERT_NE(after_edit, nullptr);
        EXPECT_NE(after_edit.get(), still_first.get()) << "an edit is a new list";
        EXPECT_EQ(scene.contentCollectCount(), per_frame_collects + 1U);
        (void)moved;

        std::printf("[measure] drawables=%zu commands=%zu moving=%lld us still=%lld us per_frame=%lld us "
                    "budget=%lld us (%d of each)\n",
                    drawables,
                    commands,
                    static_cast<long long>(moving_us),
                    static_cast<long long>(still_us),
                    static_cast<long long>(frame_us),
                    budget_us,
                    kRepetitions);
        std::fflush(stdout);

#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
        EXPECT_LE(static_cast<long long>(moving_us), budget_us)
            << "a moved camera's collection crossed the structural ceiling; the budget and the measured numbers are "
               ".ai/backlog/graphics.md T24";
#endif
    }
}

TEST(SceneTest, ATwoMaskFrameBakesOnceAndCollectsPerView)
{
    // WHY THE BAKE IS KEPT even though the Release measurement says the collection costs 1.6 ms per 2000 drawables:
    // a frame does not collect once, it collects once per (view, mask). A shadow pass drawing casters and a main
    // pass drawing everything used to be TWO walks of the same unchanged graph; the graph half is now resolved once,
    // and each pass reads it. This is the steady-state shape of the viewer, and it is the reason the table lives.
    Scene scene;
    auto  root = setIdentityRoot(scene);

    auto both = makeTriangleNode(Vec3d(-0.4, 0.0, -5.0), nullptr, u8"both"); // default layer: in every mask below
    auto caster = makeTriangleNode(Vec3d(0.4, 0.0, -5.0), nullptr, u8"caster");
    caster->setLayers(1U << 2);
    root->addChild(both);
    root->addChild(caster);

    Camera cam;
    setupLookAtCamera(cam);
    scene.setContentFrame(1);

    const auto bakes_before   = scene.contentBakeCount();
    const auto collects_before = scene.contentCollectCount();

    EXPECT_EQ(scene.collectDrawItems(&cam, kDefaultLayer)->size(), 1U) << "the main pass: the default-layer leaf";
    EXPECT_EQ(scene.collectDrawItems(&cam, 1U << 2)->size(), 1U) << "the shadow pass: the caster only";
    EXPECT_EQ(scene.collectDrawItems(&cam, kAllLayers)->size(), 2U) << "a pass that draws both";

    EXPECT_EQ(scene.contentBakeCount() - bakes_before, 1U) << "one graph, one bake, however many masks ask";
    EXPECT_EQ(scene.contentCollectCount() - collects_before, 3U) << "each (view, mask) is still its own collection";

    // And the graph changing is what buys the next bake - the same announcement the memo uses.
    caster->setOpacity(0.5F);
    EXPECT_EQ(scene.collectDrawItems(&cam, kAllLayers)->size(), 2U);
    EXPECT_EQ(scene.contentBakeCount() - bakes_before, 2U);
}

// ============ Measurement recipe: where one collection spends its time ============
TEST(SceneTest, MeasureWhereACollectionSpendsItsTime)
{
    // A RECIPE, not a gate. The bake (see Scene.cpp's detail::SceneBake) took the per-view matrix work out of a
    // collection and bought 19% (Debug, 2000 drawables) - so the remaining cost is somewhere else, and guessing
    // which part would be the usual mistake. This attributes it BY VARYING THE WORKLOAD, never by putting a
    // stopwatch in the collector (production pays that on every frame):
    //
    //   * same graph, all drawables inside the view vs all of them outside it: the walk is identical, only the
    //     COMMAND COUNT changes -> the per-command half (construction + sort) falls out as the difference;
    //   * MEASURED, the culled run is an EARLY-OUT: the root's subtree box is outside the view, so the whole table is
    //     skipped in one step (8 us for 2001 nodes). It therefore times the prune path, NOT the per-node cost - and
    //     that is itself the finding: with the bake, a view that sees nothing costs nothing;
    //   * the primitives the design note names are timed directly at the same counts, so the attribution has a
    //     cross-check rather than a story.
    std::printf("\n");
    constexpr int kRepetitions = 10;

    /// Builds a scene of @p drawables unit triangles that fills the standard camera's view.
    const auto make_scene = [](std::size_t drawables) {
        auto scene = vn::make_shared<Scene>();
        auto root  = setIdentityRoot(*scene);
        for (std::size_t index = 0; index < drawables; ++index) {
            const double x = static_cast<double>(index % 50U) * 0.04 - 1.0;
            const double y = static_cast<double>((index / 50U) % 50U) * 0.04 - 1.0;
            root->addChild(makeTriangleNode(Vec3d(x, y, -5.0), nullptr));
        }
        return scene;
    };

    /// Microseconds per call over @p kRepetitions, with the camera moved before each one (a memo miss every time).
    const auto measure_moving = [&](Scene& scene, Camera& camera, bool visible) {
        const auto begin = std::chrono::steady_clock::now();
        std::size_t last_size = 0;
        for (int step = 1; step <= kRepetitions; ++step) {
            if (visible) {
                camera.lookAt(Vec3d(0.001 * static_cast<double>(step), 0, 5), Vec3d(0, 0, 0), Vec3d(0, 1, 0));
            }
            else {
                // Looking away from the content: the same walk, the same box lookups, ZERO commands.
                camera.lookAt(Vec3d(0.001 * static_cast<double>(step), 0, 5), Vec3d(0, 0, 50), Vec3d(0, 1, 0));
            }
            last_size = scene.collectDrawItems(&camera)->size();
        }
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin).count() / kRepetitions;
        return std::make_pair(us, last_size);
    };

    for (const std::size_t drawables : { std::size_t{ 200 }, std::size_t{ 2000 } }) {
        Camera camera;
        setupLookAtCamera(camera);
        auto   scene = make_scene(drawables);
        scene->setContentFrame(1);

        const auto clear_view = measure_moving(*scene, camera, true);
        EXPECT_EQ(clear_view.second, drawables) << "the workload: every drawable is a command";
        const auto blank_view = measure_moving(*scene, camera, false);
        EXPECT_EQ(blank_view.second, 0U) << "the workload: nothing is in view, so nothing is built";

        const long long per_command = static_cast<long long>(clear_view.first) - static_cast<long long>(blank_view.first);
        std::printf("[measure-collect] drawables=%zu commands=%zu visible=%lld us culled_early_out=%lld us "
                    "=> per-command half %lld us (%.2f us/command), early-out half %lld us\n",
                    drawables,
                    clear_view.second,
                    static_cast<long long>(clear_view.first),
                    static_cast<long long>(blank_view.first),
                    per_command,
                    drawables != 0 ? static_cast<double>(per_command) / static_cast<double>(drawables) : 0.0,
                    static_cast<long long>(blank_view.first));
        std::fflush(stdout);
    }

    // The primitives, measured at the same counts: this is the cross-check on the split above. A box transform and a
    // hash-map round trip are what the per-node half is made of; a DrawItem copy plus a sort is what the
    // per-command half is made of.
    for (const std::size_t count : { std::size_t{ 200 }, std::size_t{ 2000 } }) {
        const Mat4d world = vn::math::translate(Vec3d(0.25, 0.5, -5.0));
        const Aabbd box   = Aabbd(Point3d(-1.0, -1.0, -1.0), Point3d(1.0, 1.0, 1.0));

        const auto box_begin = std::chrono::steady_clock::now();
        double     sink      = 0.0;
        for (int pass = 0; pass < kRepetitions; ++pass) {
            for (std::size_t index = 0; index < count; ++index) {
                sink += box.transformed(world).max().x;
            }
        }
        const auto box_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - box_begin).count() / kRepetitions;

        std::unordered_map<const void*, Aabbd> map;
        map.reserve(count * 2U);
        const auto map_begin = std::chrono::steady_clock::now();
        for (int pass = 0; pass < kRepetitions; ++pass) {
            map.clear();
            for (std::size_t index = 0; index < count; ++index) {
                const void* key   = reinterpret_cast<const void*>(index + 1U);
                const auto  found = map.find(key);
                if (found == map.end()) {
                    map.emplace(key, box);
                }
            }
        }
        const auto map_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - map_begin).count() / kRepetitions;

        std::vector<DrawItem> commands;
        commands.reserve(count);
        for (std::size_t index = 0; index < count; ++index) {
            DrawItem cmd;
            cmd.geometry     = geometryOf(*makeUnitTriangle());
            cmd.model_matrix = world;
            commands.push_back(std::move(cmd));
        }
        const auto copy_begin = std::chrono::steady_clock::now();
        for (int pass = 0; pass < kRepetitions; ++pass) {
            std::vector<DrawItem> into;
            into.reserve(count);
            for (const DrawItem& cmd : commands) {
                into.push_back(cmd);
            }
        }
        const auto copy_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - copy_begin).count() / kRepetitions;

        std::vector<std::pair<double, DrawItem*>> keyed;
        keyed.reserve(count);
        for (auto& cmd : commands) {
            keyed.emplace_back(1.0, &cmd);
        }
        const auto sort_begin = std::chrono::steady_clock::now();
        for (int pass = 0; pass < kRepetitions; ++pass) {
            std::stable_sort(keyed.begin(), keyed.end(), [](const std::pair<double, DrawItem*>& lhs, const std::pair<double, DrawItem*>& rhs) {
                return lhs.first < rhs.first;
            });
        }
        const auto sort_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - sort_begin).count() / kRepetitions;

        // The two halves of the list-building that happen OUTSIDE the collector: the sort key (one Mat4d x Point3d per
        // command) and the copy out of the pointer-sorted list into the shared vector (a DrawItem copy each).
        const Vec3d eye(0.0, 0.0, 5.0);
        const auto  key_begin = std::chrono::steady_clock::now();
        double      key_sink  = 0.0;
        for (int pass = 0; pass < kRepetitions; ++pass) {
            std::vector<std::pair<double, DrawItem*>> keys;
            keys.reserve(count);
            for (DrawItem& cmd : commands) {
                const auto origin = cmd.model_matrix * vn::math::Point3d(0.0, 0.0, 0.0);
                const auto key    = (origin.asVector() - eye).length2();
                key_sink += key;
                keys.emplace_back(key, &cmd);
            }
        }
        const auto key_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - key_begin).count() / kRepetitions;

        const auto ordered_begin = std::chrono::steady_clock::now();
        for (int pass = 0; pass < kRepetitions; ++pass) {
            std::vector<DrawItem> ordered;
            ordered.reserve(count);
            for (auto& [distance, cmd] : keyed) {
                (void)distance;
                ordered.push_back(std::move(*cmd));
            }
        }
        const auto ordered_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - ordered_begin).count() / kRepetitions;

        std::printf("[measure-primitive] count=%zu box_transform=%lld us hash_roundtrip=%lld us command_copy=%lld us "
                    "sort=%lld us sort_key=%lld us ordered_copy=%lld us (sink %.1f/%.1f)\n",
                    count,
                    static_cast<long long>(box_us),
                    static_cast<long long>(map_us),
                    static_cast<long long>(copy_us),
                    static_cast<long long>(sort_us),
                    static_cast<long long>(key_us),
                    static_cast<long long>(ordered_us),
                    sink,
                    key_sink);
        std::fflush(stdout);
    }
}

TEST(SceneMutationTest, ReparentingMovesTheCommandAndBothSubtreeBoxes){
    Scene scene;
    auto  root = setIdentityRoot(scene);

    auto left = vn::make_shared<MatrixTransform>();
    left->setMatrix(vn::math::translate(Vec3d(-2.0, 0.0, 0.0)));
    auto right = vn::make_shared<MatrixTransform>();
    right->setMatrix(vn::math::translate(Vec3d(2.0, 0.0, 0.0)));
    root->addChild(left);
    root->addChild(right);

    auto mover = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"mover");
    left->addChild(mover);

    Camera cam;
    setupLookAtCamera(cam);

    // The world-space box is the end result; the rebuild counter read below is the witness that the collection
    // noticed the change at all.
    const Aabbd before = scene.boundingBox();
    ASSERT_TRUE(before.isValid());
    EXPECT_NEAR(before.min().x, -2.0, 1e-9);
    EXPECT_NEAR(before.max().x, -1.0, 1e-9);

    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_NEAR(commands[0].model_matrix.element(0, 3), -2.0, 1e-9);
    const std::uint64_t bakes_before = scene.contentBakeCount();

    // The only thing that changes: which matrix sits above the mover.
    right->addChild(mover);

    EXPECT_TRUE(left->children().empty());
    EXPECT_EQ(right->children().size(), 1u);
    EXPECT_EQ(mover->parent(), right.get());

    const Aabbd after = scene.boundingBox();
    ASSERT_TRUE(after.isValid());
    EXPECT_NEAR(after.min().x, 2.0, 1e-9);
    EXPECT_NEAR(after.max().x, 3.0, 1e-9);

    commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_NEAR(commands[0].model_matrix.element(0, 3), 2.0, 1e-9);

    // The rows are REBUILT: a reparent announces on both chains, so the fold runs again instead of the table being
    // served stale (see Scene::collectDrawItems - the epoch is what decides).
    EXPECT_GT(scene.contentBakeCount(), bakes_before) << "the reparent announces on both chains";
}

TEST(SceneMutationTest, ReparentingSwapsWhichStateOverridesApply)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);

    auto material_a = vn::make_shared<Material>();
    auto material_b = vn::make_shared<Material>();
    auto program_a  = vn::make_shared<ShaderProgram>();
    program_a->setName(u8"program-a");
    auto program_b = vn::make_shared<ShaderProgram>();
    program_b->setName(u8"program-b");

    auto state_a = vn::make_shared<StateNode>();
    state_a->setMaterial(material_a);
    state_a->setProgram(program_a);
    state_a->setOpacity(0.25f);
    auto state_b = vn::make_shared<StateNode>();
    state_b->setMaterial(material_b);
    state_b->setProgram(program_b);
    state_b->setOpacity(0.5f);

    auto holder = vn::make_shared<Group>();
    holder->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    state_a->addChild(holder);
    root->addChild(state_a);
    root->addChild(state_b);

    Camera cam;
    setupLookAtCamera(cam);

    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), material_a.get());
    EXPECT_EQ(commands[0].program.get(), program_a.get());
    EXPECT_NEAR(commands[0].opacity, 0.25f, 1e-5f);

    // The override chain is re-resolved every collection, so the move changes
    // material, program and opacity together.
    state_b->addChild(holder);
    commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), material_b.get());
    EXPECT_EQ(commands[0].program.get(), program_b.get());
    EXPECT_NEAR(commands[0].opacity, 0.5f, 1e-5f);

    // And back: nothing of the other subtree sticks.
    state_a->addChild(holder);
    commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), material_a.get());
    EXPECT_EQ(commands[0].program.get(), program_a.get());
    EXPECT_NEAR(commands[0].opacity, 0.25f, 1e-5f);
}

TEST(SceneMutationTest, SwappingMaterialAndProgramTakesEffectOnTheNextCollection)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);
    auto  node = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri");
    root->addChild(node);
    auto* geom = dynamic_cast<Geometry*>(node->children().front().get());
    ASSERT_NE(geom, nullptr);

    Camera cam;
    setupLookAtCamera(cam);

    auto material_x = vn::make_shared<Material>();
    auto material_y = vn::make_shared<Material>();
    material_x->setDoubleSided(false);
    material_y->setDoubleSided(true);
    auto program_x  = vn::make_shared<ShaderProgram>();
    program_x->setName(u8"program-x");
    auto program_y = vn::make_shared<ShaderProgram>();
    program_y->setName(u8"program-y");

    geom->setMaterial(material_x);
    geom->setProgram(program_x);
    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), material_x.get());
    EXPECT_EQ(commands[0].program.get(), program_x.get());
    ASSERT_TRUE(commands[0].authored_state.cullMode.has_value());
    EXPECT_EQ(*commands[0].authored_state.cullMode, CullMode::Back);

    // A swap on the same drawable: the next collection carries the new
    // identities, not the ones it started with - and the new material's
    // two-sidedness, not the old wrapper's state.
    geom->setMaterial(material_y);
    geom->setProgram(program_y);
    commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material.asset().get(), material_y.get());
    EXPECT_EQ(commands[0].program.get(), program_y.get());
    ASSERT_TRUE(commands[0].authored_state.cullMode.has_value());
    EXPECT_EQ(*commands[0].authored_state.cullMode, CullMode::None);

    // And clearing both falls back to the inherited defaults.
    geom->setMaterial(nullptr);
    geom->setProgram(nullptr);
    commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].material, nullptr);
    EXPECT_EQ(commands[0].program, nullptr);
    EXPECT_FALSE(commands[0].authored_state.cullMode.has_value());
}

TEST(SceneMutationTest, RemovingASubtreeDropsItsCommandsAndShrinksTheBox)
{
    Scene scene;
    auto  root = setIdentityRoot(scene);

    auto keeper  = makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"keeper");
    auto removed = makeTriangleNode(Vec3d(-2, 0, -3), nullptr, u8"removed");
    root->addChild(keeper);
    root->addChild(removed);

    auto* keeper_geom  = dynamic_cast<Geometry*>(keeper->children().front().get());
    auto* removed_geom = dynamic_cast<Geometry*>(removed->children().front().get());
    ASSERT_NE(keeper_geom, nullptr);
    ASSERT_NE(removed_geom, nullptr);

    Camera cam;
    setupLookAtCamera(cam);

    // The world-space box after the removal is the end result; the rebuild counter read below is the witness that
    // the collection noticed the change.
    const Aabbd before = scene.boundingBox();
    ASSERT_TRUE(before.isValid());
    EXPECT_NEAR(before.min().x, -2.0, 1e-9);

    auto commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 2u);
    const std::uint64_t bakes_before = scene.contentBakeCount();

    root->removeChild(removed.get());
    EXPECT_EQ(root->children().size(), 1u);
    EXPECT_EQ(removed->parent(), nullptr);

    // The box shrinks with the removal, and the command disappears.
    const Aabbd after = scene.boundingBox();
    ASSERT_TRUE(after.isValid());
    EXPECT_NEAR(after.min().x, 0.0, 1e-9);
    EXPECT_NEAR(after.max().x, 1.0, 1e-9);

    commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 1u);
    EXPECT_EQ(commands[0].geometry.get(), keeper_geom);

    // The removal announces on the OLD chain, so the rows are rebuilt instead of the table being served stale.
    EXPECT_GT(scene.contentBakeCount(), bakes_before) << "the removal announces on the old chain";

    // Removal is not destruction: the detached subtree can come back.
    root->addChild(removed);
    commands = (*scene.collectDrawItems(&cam));
    ASSERT_EQ(commands.size(), 2u);
    bool removed_back = false;
    for (const DrawItem& command : commands) {
        removed_back = removed_back || command.geometry.get() == removed_geom;
    }
    EXPECT_TRUE(removed_back);
    EXPECT_NEAR(scene.boundingBox().min().x, -2.0, 1e-9);
}

TEST(RenderEngineTest, AFrameAskedFromInsideAFrameIsRefusedInsteadOfWaitingForItself)
{
    // A FRAME CANNOT BE BUILT FROM INSIDE ONE (design graphics-threading.md 2.12, C16). The engine half runs on this
    // engine's own thread, and `beginFrame` waits for the frame in flight - which, on that thread, is the caller. A
    // diagnostic sink or a hook that drove the same engine there used to hang the GUI thread with no timeout and no
    // answer; the pump knows its own thread, so the answer is a VALUE, and the interrupted frame still finishes.
    class ReentrantBackend : public MockBackend
    {
      public:
        sptr<RenderEngine> reenter_engine;
        bool             asked{ false };
        FrameCallOutcome nested_frame{};
        PrepareReport    nested_prepare{};
        bool             nested_wait{ true };

        PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
        {
            if (!asked && reenter_engine != nullptr) {
                asked          = true;
                nested_frame   = reenter_engine->frame();
                nested_prepare = reenter_engine->prepare();
                nested_wait    = reenter_engine->waitForFrame(std::chrono::milliseconds(0));
            }
            return MockBackend::executeFrame(frame, present_to);
        }
    };

    auto backend = vn::make_shared<ReentrantBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish(); // the host's verb (see Scene::publish)

    backend->reenter_engine = engine;
    engine->setFrameThreading(FrameThreading::EngineThread);
    ASSERT_TRUE(engine->frame().submitted());
    ASSERT_TRUE(engine->waitForFrame(std::chrono::milliseconds(5000)))
        << "the outer frame is answered: the ask from inside it did not take the engine down";

    EXPECT_TRUE(backend->asked) << "the backend asked from inside the frame";
    EXPECT_EQ(backend->nested_frame.status, FrameCallOutcome::Status::NotReady) << "nothing was driven";
    EXPECT_EQ(backend->nested_frame.reason, EngineNotReadyReason::Reentrant);
    EXPECT_EQ(backend->nested_prepare.status, PrepareReport::Status::NotReady);
    EXPECT_EQ(backend->nested_prepare.reason, EngineNotReadyReason::Reentrant);
    EXPECT_FALSE(backend->nested_wait) << "waitForFrame from the frame thread cannot wait for that frame";
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented) << "the interrupted frame still presented";
}

TEST(RenderEngineTest, AFrameFromASecondHostThreadIsRefusedInsteadOfRacingTheCompile)
{
    // THE INTERVAL HAS ONE OWNER, AND BOTH WAYS OF FINDING IT TAKEN ARE VALUES (design 2.17 / `FramePump::Build`).
    // A second host thread used to race the first one's compile: `slot_` / `current_` are plain members, so the two
    // could rotate the same slot. It is refused now, and so is a call from the thread that already holds the interval -
    // which is what the peers do at their entry point (WebGPU: thread-affine; Unity: throws; Godot: thread guard) and
    // what the queue-less design allows (UE/Godot accept several producers only through a command queue).
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    // A PASS NAMED A SCENE NOBODY PUBLISHED: the compile says so, which is the one report this test can stop inside
    // (the same trick `PlanTest.APlanFromAnotherThreadIsRefusedWhileThisOneCompiles` uses).
    auto     camera      = vn::make_shared<Camera>();
    auto     unpublished = vn::make_shared<Scene>();
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = unpublished;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    std::mutex              gate;
    std::condition_variable changed;
    bool                    inside   = false;
    bool                    released = false;
    bool                    nested_asked{ false }; // written by the one thread that reports (the driver)
    FrameCallOutcome        nested{};
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (!nested_asked) {
            // THE SAME THREAD, INSIDE THE CONTENT HALF: "I already hold it" is the other refusal (`Reentrant`).
            nested_asked = true;
            nested       = engine->frame();
        }
        std::unique_lock<std::mutex> lock(gate);
        if (inside) {
            return;
        }
        inside = true;
        changed.notify_all();
        changed.wait(lock, [&] { return released; });
    });

    FrameCallOutcome outer{};
    std::thread      driver([&] { outer = engine->frame(); });
    {
        std::unique_lock<std::mutex> lock(gate);
        const bool                   entered = changed.wait_for(lock, std::chrono::seconds(5), [&] { return inside; });
        EXPECT_TRUE(entered) << "the driver's compile reported, so the interval is held";
    }

    // THE OTHER HOST THREAD, WHILE THE FIRST ONE IS STOPPED INSIDE ITS COMPILE.
    const FrameCallOutcome second = engine->frame();
    EXPECT_EQ(second.status, FrameCallOutcome::Status::NotReady) << "nothing was driven";
    EXPECT_EQ(second.reason, EngineNotReadyReason::Concurrent);
    const PrepareReport second_prepare = engine->prepare();
    EXPECT_EQ(second_prepare.status, PrepareReport::Status::NotReady);
    EXPECT_EQ(second_prepare.reason, EngineNotReadyReason::Concurrent);
    EXPECT_EQ(engine->frameNumber(), 1U) << "a refused call takes no frame number";
    EXPECT_FALSE(engine->waitForFrame(std::chrono::milliseconds(0))) << "waiting is allowed; entering is not";

    {
        const std::lock_guard<std::mutex> lock(gate);
        released = true;
    }
    changed.notify_all();
    driver.join();

    EXPECT_EQ(nested.status, FrameCallOutcome::Status::NotReady) << "a frame asked from inside the compile drove nothing";
    EXPECT_EQ(nested.reason, EngineNotReadyReason::Reentrant);
    EXPECT_TRUE(outer.ran()) << "the driver's own frame still ran";
    EXPECT_EQ(engine->presentRecord().frame, 1U);
}

/*
 * @brief A prepare asked from inside a prepare is refused as a value, and the outer one still answers.
 *
 * A prepare is a BUILD (see FramePump::beginBuild): it walks the pass table a frame's compile walks, so an entry from
 * inside it is the same self-wait - and the same two answers. The unpublished scene is where the compile reports, i.e.
 * inside the interval.
 */
TEST(RenderEngineTest, APrepareFromInsideAPreparesCompileIsRefusedInsteadOfWaitingForItself)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto     camera      = vn::make_shared<Camera>();
    auto     unpublished = vn::make_shared<Scene>();
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = unpublished;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    bool             nested_asked{ false };
    FrameCallOutcome nested_frame{};
    PrepareReport    nested_prepare{};
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (nested_asked) {
            return;
        }
        nested_asked   = true;
        nested_frame   = engine->frame();
        nested_prepare = engine->prepare();
    });

    const PrepareReport outer = engine->prepare();
    EXPECT_TRUE(nested_asked) << "the compile reported, so the interval was held while the sink ran";
    EXPECT_EQ(nested_frame.status, FrameCallOutcome::Status::NotReady) << "a frame asked from inside the prepare drove nothing";
    EXPECT_EQ(nested_frame.reason, EngineNotReadyReason::Reentrant);
    EXPECT_EQ(nested_prepare.status, PrepareReport::Status::NotReady);
    EXPECT_EQ(nested_prepare.reason, EngineNotReadyReason::Reentrant) << "and a prepare asked from inside it says the same";
    EXPECT_NE(outer.status, PrepareReport::Status::NotReady) << "the outer prepare is the one that ran";
    EXPECT_EQ(engine->frameNumber(), 0U) << "a prepare takes no frame number, and the refusals took none either";
    EXPECT_TRUE(engine->frame().ran()) << "the interval was released: the next frame is not refused";
}

/*
 * @brief Two host threads preparing at once leave ONE answer that is not a refusal, and one that is.
 *
 * `prepare()` is an entry like `frame()` (design 2.17): it is refused, never queued, and the refusal is a value the
 * driver thread's own hook cannot stall. The second half matters as much - the driver's prepare must still complete, so
 * a refused caller never leaves the interval held.
 */
TEST(RenderEngineTest, TwoHostThreadsPreparingAtOnceLeaveOneAnswered)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto     camera      = vn::make_shared<Camera>();
    auto     unpublished = vn::make_shared<Scene>();
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = unpublished;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    std::mutex              gate;
    std::condition_variable changed;
    bool                    inside   = false;
    bool                    released = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        std::unique_lock<std::mutex> lock(gate);
        // THE FIRST REPORT IS INSIDE THE COMPILE, and the ones after it are the outer call's own: only the first block
        // (a later one would be the same thread waiting on itself by test design, not by product design).
        if (inside) {
            return;
        }
        inside = true;
        changed.notify_all();
        changed.wait(lock, [&] { return released; });
    });

    PrepareReport first{};
    std::thread   driver([&] { first = engine->prepare(); });
    {
        std::unique_lock<std::mutex> lock(gate);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&] { return inside; })) << "the driver is inside";
    }

    const PrepareReport second = engine->prepare();
    EXPECT_EQ(second.status, PrepareReport::Status::NotReady) << "nothing was prepared by the second caller";
    EXPECT_EQ(second.reason, EngineNotReadyReason::Concurrent) << "and it was told why, at once";
    EXPECT_EQ(engine->frameNumber(), 0U);

    {
        const std::lock_guard<std::mutex> lock(gate);
        released = true;
    }
    changed.notify_all();
    driver.join();
    EXPECT_NE(first.status, PrepareReport::Status::NotReady) << "the prepare that held the interval still answered";
    EXPECT_TRUE(engine->frame().ran()) << "and it released it";
}

/*
 * @brief A second host thread drives the NEXT frame: the interval is a claim, not a thread affinity.
 *
 * Design 2.17's "in turn, only not at once": each turn waits for its own frame, so the hand-off covers everything the
 * content half writes (`slot_`, `current_`, the frame clock) and every frame is numbered exactly once. It is also the
 * cross-thread wait: the thread that drove a frame is not the thread that answers it (FrameThreading::EngineThread).
 */
TEST(RenderEngineTest, ASecondHostThreadDrivesTheNextFrameOnceTheIntervalIsFree)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish();

    engine->setFrameThreading(FrameThreading::EngineThread);
    constexpr int              kFrames = 6;
    std::vector<std::uint64_t> numbers;
    numbers.reserve(kFrames);
    for (int frame = 0; frame < kFrames; ++frame) {
        std::thread driver([&] {
            EXPECT_TRUE(engine->frame().submitted()) << "turn " << frame << " drove a frame";
            EXPECT_TRUE(engine->waitForFrame(std::chrono::milliseconds(5000))) << "turn " << frame << " was answered";
            numbers.push_back(engine->frameNumber());
        });
        driver.join();
    }
    engine->setFrameThreading(FrameThreading::Inline);

    ASSERT_EQ(numbers.size(), static_cast<std::size_t>(kFrames));
    for (int frame = 0; frame < kFrames; ++frame) {
        EXPECT_EQ(numbers[static_cast<std::size_t>(frame)], static_cast<std::uint64_t>(frame) + 1U)
            << "turn " << frame << " got the number of the frame it drove";
    }
    EXPECT_EQ(engine->frameNumber(), static_cast<std::uint64_t>(kFrames));
    EXPECT_EQ(engine->presentRecord().frame, static_cast<std::uint64_t>(kFrames));
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);
}

/*
 * @brief Several threads may WAIT for the same frame - waiting is what a second thread is for.
 *
 * The boundary of 2.17: entry is refused, waiting is not. A screenshot thread beside a UI thread both wait for the frame
 * they asked for, and both must see the same completion - the one-in-flight handshake is the runner's, so nobody waits
 * for a notification that was sent to somebody else.
 */
TEST(RenderEngineTest, TwoThreadsWaitingForOneFrameAreBothAnswered)
{
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish();

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the frame is IN FLIGHT, and cannot finish on its own

    std::atomic<int> answered{ 0 };
    const auto       waiter = [&] {
        if (engine->waitForFrame(1U, std::chrono::milliseconds(5000))) {
            ++answered;
        }
    };
    std::thread first(waiter);
    std::thread second(waiter);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(answered.load(), 0) << "neither returned while the frame was in flight";

    backend->release();
    first.join();
    second.join();
    EXPECT_EQ(answered.load(), 2) << "both waiters were answered by the same completion";
    EXPECT_EQ(engine->presentRecord().frame, 1U);
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);
    engine->setFrameThreading(FrameThreading::Inline);
}

/*
 * @brief A sink may drive ANOTHER engine from inside this one's frame: two engines are two intervals.
 *
 * One thread-local per thread would read "this thread is building" for both, so the second engine would be refused as a
 * re-entry of an interval it does not hold - and the outer build's ownership would be lost on the way back
 * (`FramePump::Build::previous_` is what puts it back).
 */
TEST(RenderEngineTest, ASinkDrivingAnotherEngineLeavesTheFirstOneWhole)
{
    auto backend_a = vn::make_shared<MockBackend>();
    auto engine_a  = vn::make_shared<RenderEngine>();
    engine_a->setDevice(backend_a);
    ASSERT_TRUE(engine_a->initialize());

    auto scene_b = vn::make_shared<Scene>();
    auto root_b  = setIdentityRoot(*scene_b);
    root_b->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri_b"));
    auto camera_b = vn::make_shared<Camera>();
    setupLookAtCamera(*camera_b);
    auto backend_b = vn::make_shared<MockBackend>();
    auto engine_b  = vn::make_shared<RenderEngine>();
    engine_b->setDevice(backend_b);
    ASSERT_TRUE(engine_b->initialize());
    PassDesc pass_b;
    pass_b.camera  = camera_b;
    pass_b.content = scene_b;
    (void)vn::test::applyPassForTest(engine_b, std::move(pass_b), 0);
    (void)scene_b->publish();

    // A's picture is the one whose compile reports (see the case above): the sink is where the nesting happens.
    auto     camera_a      = vn::make_shared<Camera>();
    auto     unpublished_a = vn::make_shared<Scene>();
    PassDesc pass_a;
    pass_a.camera  = camera_a;
    pass_a.content = unpublished_a;
    (void)vn::test::applyPassForTest(engine_a, std::move(pass_a), 0);

    bool             nested_asked{ false };
    FrameCallOutcome nested_other{};
    FrameCallOutcome nested_own{};
    std::uint64_t    nested_other_number{ 0 };
    engine_a->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (nested_asked) {
            return;
        }
        nested_asked        = true;
        nested_other        = engine_b->frame();
        nested_other_number = engine_b->frameNumber();
        // ...AND THE OUTER ENGINE'S INTERVAL IS STILL ITS OWN, which is what the restore has to get right.
        nested_own          = engine_a->frame();
    });

    const FrameCallOutcome outer = engine_a->frame();
    EXPECT_TRUE(outer.ran()) << "the interrupted frame still ran";
    EXPECT_TRUE(nested_asked) << "the sink ran inside A's compile";
    EXPECT_TRUE(nested_other.ran()) << "another engine's interval is not A's - it ran whole, inline";
    EXPECT_EQ(nested_other_number, 1U) << "and it took its own number";
    EXPECT_EQ(nested_own.status, FrameCallOutcome::Status::NotReady) << "A asked from inside A is still refused";
    EXPECT_EQ(nested_own.reason, EngineNotReadyReason::Reentrant);
    EXPECT_EQ(engine_b->presentRecord().frame, 1U) << "B's frame was answered whole";
    EXPECT_EQ(engine_b->presentRecord().outcome, PresentOutcome::Presented);
    EXPECT_EQ(engine_a->presentRecord().frame, 1U) << "and A's frame was answered after it";
}

/*
 * @brief A mode change from another host thread is refused while a frame is being built - with the cause, and not applied.
 *
 * `setFrameThreading` changes the fact a frame asks before it builds, and switching back joins the thread an answer runs
 * on, so it is an interval verb (design 2.17 / FramePump::setThreaded). It used to write `runner_` beside the frame's
 * reads of it - a race on a `unique_ptr` instead of a refusal - and it said nothing, so a host believed its frames had
 * moved. Now the mode stays put and `engine.threading.refused_in_flight` says why, once.
 */
TEST(RenderEngineTest, AnInitializeFromTheFrameThreadIsRefusedAndLeavesTheEngineReady)
{
    class ReportingInitializeBackend : public MockBackend
    {
      public:
        PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
        {
            if (report_next) {
                report_next = false;
                emitDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::SubmissionFailed, u8"synthetic frame failure");
            }
            return MockBackend::executeFrame(frame, present_to);
        }
        bool report_next = false;
    };

    auto backend = vn::make_shared<ReportingInitializeBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());
    ASSERT_EQ(engine->setFrameThreading(FrameThreading::EngineThread).status, FrameThreadingOutcome::Status::Applied);

    std::atomic<int>  calls{ 0 };
    std::atomic<int>  refusals{ 0 };
    std::atomic<bool> returned{ true };
    engine->setDiagnosticSink([&](const RenderDiagnostic& diagnostic) {
        if (diagnostic.category == DiagnosticCategory::SubmissionFailed) {
            calls.fetch_add(1);
            returned.store(engine->initialize().applied()); // the attach asked from inside a frame cannot wait for itself
            return;
        }
        if (diagnostic.code == u8"engine.initialize.refused_from_frame") {
            refusals.fetch_add(1);
        }
    });

    backend->report_next = true;
    ASSERT_TRUE(engine->frame().submitted());
    ASSERT_TRUE(engine->waitForFrame(std::chrono::seconds(5))) << "the frame that reported is still answered";
    EXPECT_EQ(calls.load(), 1);
    EXPECT_FALSE(returned.load()) << "initialize() was refused and reported false";
    EXPECT_EQ(refusals.load(), 1) << "one report per episode, with its own code";
    EXPECT_EQ(engine->frameThreading(), FrameThreading::EngineThread) << "the refused attach changed nothing";

    ASSERT_TRUE(engine->frame().submitted()) << "the engine still drives frames after the refusal";
    ASSERT_TRUE(engine->waitForFrame(std::chrono::seconds(5)));
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);

    EXPECT_TRUE(engine->initialize()) << "between frames the same attach is accepted";
    engine->setFrameThreading(FrameThreading::Inline);
    engine->shutdown();
}

TEST(RenderEngineTest, AnInitializeFromAnotherThreadWaitsForTheFrameInFlight)
{
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());
    ASSERT_EQ(engine->setFrameThreading(FrameThreading::EngineThread).status, FrameThreadingOutcome::Status::Applied);

    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the engine half is inside the frame, and the interval is still answering

    std::atomic<bool> returned{ false };
    std::atomic<bool> ready{ false };
    std::thread       initializer([&] {
        ready.store(engine->initialize().applied());
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(returned.load()) << "an attach from another thread waits for the frame in flight, not races it";

    backend->release();
    initializer.join();
    EXPECT_TRUE(returned.load());
    EXPECT_TRUE(ready.load()) << "the waiting attach succeeds once the interval is quiet";
    EXPECT_TRUE(engine->waitForFrame(std::chrono::seconds(5)));

    engine->setFrameThreading(FrameThreading::Inline);
    engine->shutdown();
}

TEST(RenderEngineTest, TheCompositionStateIsReadSafelyWhileAnotherThreadSwapsTheDevice)
{
    auto first  = vn::make_shared<MockBackend>();
    auto second = vn::make_shared<MockBackend>();
    auto engine = vn::make_shared<RenderEngine>();
    engine->setDevice(first);
    ASSERT_TRUE(engine->initialize());

    std::atomic<bool> stop{ false };
    std::thread       reader([&] {
        while (!stop.load(std::memory_order_acquire)) {
            (void)engine->device();
            (void)engine->capabilities();
            (void)engine->frameReport();
            (void)engine->defaultContentProgram();
            (void)engine->diagnosticCount();
        }
    });

    for (int iteration = 0; iteration < 200; ++iteration) {
        engine->setDevice((iteration % 2 == 0) ? second : first);
        (void)engine->initialize();
    }
    stop.store(true, std::memory_order_release);
    reader.join();

    // The engine still drives a frame after the concurrent readers and swaps.
    ASSERT_TRUE(engine->initialize());
    EXPECT_TRUE(engine->frame().ran());
    engine->shutdown();
}

TEST(RenderEngineTest, ATargetBoundWhileAFrameIsAnsweredTakesEffectOnTheNextFrame)
{
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    auto area = engine->createArea(engine);
    ASSERT_TRUE(engine->initialize());
    ASSERT_EQ(area->target(), &backend->surface_half);
    area->resize(320, 200, 1.0);
    ASSERT_EQ(engine->setFrameThreading(FrameThreading::EngineThread).status, FrameThreadingOutcome::Status::Applied);

    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the frame's engine half already applied the first target's size and is inside present
    EXPECT_EQ(backend->surface_half.resize_calls, 1);

    MockBackend::MockSurface second;
    area->bindTarget(&second);
    EXPECT_EQ(second.resize_calls, 0) << "the answered frame keeps the target it captured";
    EXPECT_EQ(second.present_calls, 0);

    backend->release();
    ASSERT_TRUE(engine->waitForFrame(std::chrono::seconds(5)));
    EXPECT_EQ(backend->surface_half.present_calls, 1) << "the frame in flight presented through the old target";
    EXPECT_EQ(second.resize_calls, 0) << "a binding made while a frame is answered belongs to the next frame";
    EXPECT_EQ(second.present_calls, 0);

    ASSERT_TRUE(engine->frame().submitted());
    ASSERT_TRUE(engine->waitForFrame(std::chrono::seconds(5)));
    EXPECT_EQ(second.resize_calls, 1) << "the next frame hands the established size to the new target once";
    EXPECT_EQ(second.last_surface_width, 320);
    EXPECT_EQ(second.last_surface_height, 200);
    EXPECT_EQ(second.present_calls, 1);
    EXPECT_EQ(backend->surface_half.resize_calls, 1) << "the old target is not touched again";

    engine->setFrameThreading(FrameThreading::Inline);
    engine->shutdown();
}

TEST(RenderEngineTest, ASecondThreadCannotChangeTheFrameThreadWhileAFrameIsInFlight)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto     camera      = vn::make_shared<Camera>();
    auto     unpublished = vn::make_shared<Scene>();
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = unpublished;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    std::mutex              gate;
    std::condition_variable changed;
    bool                    inside   = false;
    bool                    released = false;
    int                     refusals = 0;
    engine->setDiagnosticSink([&](const RenderDiagnostic& diagnostic) {
        std::unique_lock<std::mutex> lock(gate);
        if (diagnostic.code == u8"engine.threading.refused_in_flight") {
            ++refusals;
        }
        if (inside) {
            return;
        }
        inside = true;
        changed.notify_all();
        changed.wait(lock, [&] { return released; });
    });

    FrameCallOutcome outer{};
    std::thread      driver([&] { outer = engine->frame(); });
    {
        std::unique_lock<std::mutex> lock(gate);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&] { return inside; })) << "the driver is inside its compile";
    }

    engine->setFrameThreading(FrameThreading::EngineThread);
    EXPECT_EQ(engine->frameThreading(), FrameThreading::Inline) << "the mode did not change under the frame";
    engine->setFrameThreading(FrameThreading::EngineThread);
    {
        const std::lock_guard<std::mutex> lock(gate);
        EXPECT_EQ(refusals, 1) << "the same refusal is reported once per episode, not once per call";
        released = true;
    }
    changed.notify_all();
    driver.join();

    EXPECT_TRUE(outer.ran()) << "the frame that held the interval was left alone";
    {
        const std::lock_guard<std::mutex> lock(gate);
        EXPECT_EQ(refusals, 1);
    }

    // BETWEEN FRAMES THE SAME CALL LANDS, and the mode is readable from any thread.
    engine->setFrameThreading(FrameThreading::EngineThread);
    EXPECT_EQ(engine->frameThreading(), FrameThreading::EngineThread);
    engine->setFrameThreading(FrameThreading::Inline);
    EXPECT_EQ(engine->frameThreading(), FrameThreading::Inline);
}

/*
 * @brief A shutdown asked from the frame thread is REFUSED, and the engine keeps running.
 *
 * The vk backend reports a lost device through the engine's route, so the host's sink runs ON THE FRAME THREAD. A sink
 * that reacts by shutting the engine down used to get a half-done teardown: the pump could not join the thread it was
 * running on and returned before clearing its runner, and that runner had left its loop - so the next frame was handed
 * to it, never ran (`waitForFrame` timed out), and the frame after blocked for ever in `beginFrame`'s `waitIdle`. A
 * teardown is an interval entry now: it refuses with the cause, says it once, and tears NOTHING down.
 */
TEST(RenderEngineTest, AShutdownFromTheFrameThreadIsRefusedAndTheEngineKeepsRunning)
{
    class ReportingBackend : public GatedBackend
    {
      public:
        PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
        {
            if (report_next) {
                report_next = false;
                // A LOST DEVICE IS WHAT THE BACKEND REPORTS FROM ITS FRAME BODY (see Device's lost path): the sink below
                // therefore runs on the frame thread, which is the thread a shutdown cannot join.
                emitDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::SubmissionFailed, u8"synthetic lost device");
            }
            return GatedBackend::executeFrame(frame, present_to);
        }
        bool report_next = false;
    };

    auto backend = vn::make_shared<ReportingBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish();
    engine->setFrameThreading(FrameThreading::EngineThread);

    std::atomic<int> refusals{ 0 };
    engine->setDiagnosticSink([&](const RenderDiagnostic& diagnostic) {
        if (diagnostic.category == DiagnosticCategory::SubmissionFailed) {
            // THE HOST'S REACTION, ON THE THREAD THE BACKEND REPORTED FROM: the frame asking for its own teardown.
            engine->shutdown();
            return;
        }
        if (diagnostic.code == u8"engine.shutdown.refused_from_frame") {
            refusals.fetch_add(1);
        }
    });

    backend->report_next = true;
    ASSERT_TRUE(engine->frame().submitted());
    ASSERT_TRUE(engine->waitForFrame(std::chrono::seconds(5))) << "the frame that reported is answered";
    EXPECT_EQ(refusals.load(), 1) << "the refusal is said once, with the cause";
    EXPECT_EQ(engine->frameThreading(), FrameThreading::EngineThread) << "nothing was torn down: the pump still has its thread";

    // THE WEDGE THIS RECORDS: with a runner that had left its loop, this frame was handed over, never run, and every
    // later frame blocked in `beginFrame`'s `waitIdle`.
    ASSERT_TRUE(engine->frame().submitted()) << "the engine still drives frames";
    EXPECT_TRUE(engine->waitForFrame(std::chrono::seconds(5))) << "the frame after the refusal is answered";
    EXPECT_EQ(engine->presentRecord().frame, 2U);

    // AND THE SAME CALL LANDS BETWEEN FRAMES.
    engine->shutdown();
    EXPECT_EQ(engine->frame().status, FrameCallOutcome::Status::NotReady) << "the engine is detached";
}

/*
 * @brief A shutdown asked from another host thread while a frame is BUILT is refused, not waited and not half applied.
 *
 * The same rule as a mode change (design 2.17): the content half is the other thread's own call, so this one belongs
 * between frames. Waiting would be one host thread blocked behind another's hook, and tearing down beside it would
 * release the tables that compile is walking.
 */
TEST(RenderEngineTest, ASecondThreadCannotShutTheEngineDownWhileAFrameIsBeingBuilt)
{
    auto backend = vn::make_shared<MockBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera      = vn::make_shared<Camera>();
    auto unpublished = vn::make_shared<Scene>();
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = unpublished; // never published: the compile reports from inside itself
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    std::mutex              gate;
    std::condition_variable changed;
    bool                    inside   = false;
    bool                    released = false;
    std::atomic<int>        refusals{ 0 };
    engine->setDiagnosticSink([&](const RenderDiagnostic& diagnostic) {
        std::unique_lock<std::mutex> lock(gate);
        if (diagnostic.code == u8"engine.shutdown.refused_in_flight") {
            refusals.fetch_add(1);
        }
        if (inside) {
            return;
        }
        inside = true;
        changed.notify_all();
        changed.wait(lock, [&] { return released; });
    });

    FrameCallOutcome outer{};
    std::thread      driver([&] { outer = engine->frame(); });
    {
        std::unique_lock<std::mutex> lock(gate);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&] { return inside; }))
            << "the driver is inside its compile";
    }

    engine->shutdown();
    {
        const std::lock_guard<std::mutex> lock(gate);
        EXPECT_EQ(refusals.load(), 1) << "the refusal is said once, with the cause";
        released = true;
    }
    changed.notify_all();
    driver.join();
    EXPECT_TRUE(outer.ran()) << "the frame that held the interval was left alone";

    // BETWEEN FRAMES THE SAME CALL LANDS, and the detach is visible: a frame is no longer driven.
    engine->shutdown();
    EXPECT_EQ(engine->frame().status, FrameCallOutcome::Status::NotReady);
}

/*
 * @brief The one asymmetry of a mode change: it REFUSES a build, and WAITS for an answer already in flight.
 *
 * The two halves of the interval are not alike. A content half is the host's own hook, so a switch asked beside it is
 * refused (it would be one host thread waiting for another's hook). An answer is bounded and is what the thread is
 * running, so switching back to inline must LET IT FINISH before joining - refusing there would strand a frame that is
 * already recorded, and joining under it would be a join on a thread inside its own job (design 2.17).
 */
TEST(RenderEngineTest, SwitchingBackToInlineWaitsForAnAnswerInsteadOfRefusingIt)
{
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto scene = vn::make_shared<Scene>();
    auto root  = setIdentityRoot(*scene);
    root->addChild(makeTriangleNode(Vec3d(0, 0, -3), nullptr, u8"tri"));
    auto camera = vn::make_shared<Camera>();
    setupLookAtCamera(*camera);
    PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish();

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered(); // the ANSWER half is inside the device

    std::atomic<bool> returned{ false };
    std::thread       switcher([&] {
        engine->setFrameThreading(FrameThreading::Inline);
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(returned.load()) << "the switch waits for the answer, it does not refuse it";
    EXPECT_EQ(engine->frameThreading(), FrameThreading::EngineThread) << "and the old mode stands while it waits";

    backend->release();
    switcher.join();
    EXPECT_TRUE(returned.load());
    EXPECT_EQ(engine->frameThreading(), FrameThreading::Inline);
    EXPECT_EQ(engine->presentRecord().frame, 1U) << "the frame in flight was answered, not disturbed";
    EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);
}

/*
 * @brief A callback on the engine thread is refused as Reentrant/from-frame while another host thread waits for that answer.
 *
 * The content thread's next `frame()` claims the interval BEFORE it waits in `claimFrame` for the previous answer
 * (`waitIdle`), so the engine thread's callback runs with `compiling_` already set by another thread. Its ask is
 * still a self-wait of the thread that is answering the frame, not a second host thread's concurrent entry: the cause
 * is Reentrant and the lifecycle refusals are the from-frame ones. Every entry shares `FramePump::takeInterval`, so
 * one case observes all four outcomes.
 */
TEST(RenderEngineTest, AFrameThreadCallbackIsRefusedAsReentrantWhileAnotherThreadWaitsForItsAnswer)
{
    class GateThenReportBackend : public MockBackend
    {
      public:
        PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
        {
            if (first.exchange(false)) {
                {
                    std::unique_lock<std::mutex> lock(gate);
                    entered = true;
                    changed.notify_all();
                    changed.wait(lock, [this] { return released; });
                }
                // The probe report runs on the engine thread while the second frame's caller is blocked in
                // `claimFrame`'s wait for this very answer.
                emitDiagnostic(DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest, u8"probe");
            }
            return MockBackend::executeFrame(frame, present_to);
        }

        void waitEntered()
        {
            std::unique_lock<std::mutex> lock(gate);
            changed.wait(lock, [this] { return entered; });
        }

        void release()
        {
            const std::lock_guard<std::mutex> lock(gate);
            released = true;
            changed.notify_all();
        }

      private:
        std::atomic<bool>       first{ true };
        std::mutex              gate;
        std::condition_variable changed;
        bool                    entered{ false };
        bool                    released{ false };
    };

    auto backend = vn::make_shared<GateThenReportBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());
    ASSERT_EQ(engine->setFrameThreading(FrameThreading::EngineThread).status, FrameThreadingOutcome::Status::Applied);

    std::atomic<bool>     probed{ false };
    std::atomic<int>      threading_from_frame{ 0 };
    std::atomic<int>      threading_in_flight{ 0 };
    std::atomic<int>      shutdown_from_frame{ 0 };
    std::atomic<int>      shutdown_in_flight{ 0 };
    FrameCallOutcome      nested_frame{};
    PrepareReport         nested_prepare{};
    std::optional<FrameThreadingOutcome> nested_mode;
    engine->setDiagnosticSink([&](const RenderDiagnostic& diagnostic) {
        if (diagnostic.code == u8"engine.threading.refused_from_frame") {
            threading_from_frame.fetch_add(1);
        }
        if (diagnostic.code == u8"engine.threading.refused_in_flight") {
            threading_in_flight.fetch_add(1);
        }
        if (diagnostic.code == u8"engine.shutdown.refused_from_frame") {
            shutdown_from_frame.fetch_add(1);
        }
        if (diagnostic.code == u8"engine.shutdown.refused_in_flight") {
            shutdown_in_flight.fetch_add(1);
        }
        if (!probed.exchange(true)) {
            nested_frame   = engine->frame();
            nested_prepare = engine->prepare();
            nested_mode    = engine->setFrameThreading(FrameThreading::Inline);
            engine->shutdown();
        }
    });

    ASSERT_TRUE(engine->frame().submitted()) << "frame 1 is answering on the engine thread";
    backend->waitEntered();

    FrameCallOutcome second{};
    std::thread      driver([&] { second = engine->frame(); }); // claims the interval, waits for frame 1's answer
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    backend->release();
    driver.join();

    EXPECT_TRUE(engine->waitForFrame(std::chrono::seconds(5)));
    EXPECT_TRUE(engine->waitForFrame(1U, std::chrono::milliseconds(5000)));
    EXPECT_EQ(nested_frame.status, FrameCallOutcome::Status::NotReady);
    EXPECT_EQ(nested_frame.reason, EngineNotReadyReason::Reentrant);
    EXPECT_EQ(nested_prepare.status, PrepareReport::Status::NotReady);
    EXPECT_EQ(nested_prepare.reason, EngineNotReadyReason::Reentrant);
    ASSERT_TRUE(nested_mode.has_value());
    EXPECT_EQ(nested_mode->status, FrameThreadingOutcome::Status::RefusedFromFrame);
    EXPECT_EQ(threading_from_frame.load(), 1) << "the mode change is refused with the from-frame cause, once";
    EXPECT_EQ(threading_in_flight.load(), 0) << "the engine thread is not a second host thread";
    EXPECT_EQ(shutdown_from_frame.load(), 1) << "the teardown is refused with the from-frame cause, once";
    EXPECT_EQ(shutdown_in_flight.load(), 0);
    EXPECT_EQ(engine->frameThreading(), FrameThreading::EngineThread) << "nothing was torn down or switched";
    EXPECT_EQ(second.status, FrameCallOutcome::Status::Submitted) << "the waiting frame ran once the first answered";
    EXPECT_EQ(engine->presentRecord().frame, 2U);

    engine->setDiagnosticSink({});
    engine->setFrameThreading(FrameThreading::Inline);
    engine->shutdown();
}

/*
 * @brief Two host threads setting the SAME new device create and release one driver: the waiting call is a no-op.
 *
 * The idempotence check used to sit before the lifecycle lease, so a second caller that read the old device and then
 * waited could tear down and rebuild the device the first caller had just applied - two drivers, one needless split of
 * the session the first was about to use. Re-checking under the lease makes "setting the same instance again is a
 * no-op" linearizable.
 */
TEST(RenderEngineTest, ASecondSetterOfTheSameDeviceFindsItAppliedAndTearsNothingDown)
{
    class BlockingReleaseBackend : public MockBackend
    {
      public:
        void releaseFrameDriver(RenderFrameExecutor& session) override
        {
            ++release_calls;
            {
                std::unique_lock<std::mutex> lock(gate);
                release_entered = true;
                changed.notify_all();
                changed.wait(lock, [this] { return release_may_proceed; });
            }
            MockBackend::releaseFrameDriver(session);
        }

        void waitReleaseEntered()
        {
            std::unique_lock<std::mutex> lock(gate);
            changed.wait(lock, [this] { return release_entered; });
        }

        void allowRelease()
        {
            const std::lock_guard<std::mutex> lock(gate);
            release_may_proceed = true;
            changed.notify_all();
        }

        std::atomic<int> release_calls{ 0 };

      private:
        std::mutex              gate;
        std::condition_variable changed;
        bool                    release_entered{ false };
        bool                    release_may_proceed{ false };
    };

    auto first  = vn::make_shared<BlockingReleaseBackend>();
    auto second = vn::make_shared<MockBackend>();
    auto engine = vn::make_shared<RenderEngine>();
    engine->setDevice(first);
    ASSERT_TRUE(engine->initialize());

    // The first swap blocks inside the old device's driver release, after passing its own fast check and while
    // still holding the lifecycle interval - the window in which the second caller passes its fast check too.
    std::thread      first_swap([&] { engine->setDevice(second); });
    first->waitReleaseEntered();

    std::atomic<bool> second_done{ false };
    std::thread       second_swap([&] {
        engine->setDevice(second);
        second_done.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(second_done.load()) << "the second swap waits for the interval the first holds";
    first->allowRelease();
    first_swap.join();
    second_swap.join();

    EXPECT_TRUE(second_done.load());
    EXPECT_EQ(first->release_calls.load(), 1) << "the old device's driver was returned once";
    EXPECT_EQ(second->sessions_created, 1) << "the waiting setDevice saw the same device already applied";
    EXPECT_EQ(second->sessions_released, 0) << "and did not release and recreate its driver";
    EXPECT_EQ(engine->device(), second.get());
    EXPECT_TRUE(engine->initialize());
    EXPECT_TRUE(engine->frame().ran());
    engine->shutdown();
}

/*
 * @brief A numbered frame waits through its CONTENT half in both run positions, not only after it was handed over.
 *
 * The frame number is handed out when the build starts. A host thread waiting for that number used to ride the
 * runner's idle signal (quiet before the engine half is submitted, and always quiet inline), so it answered false
 * before the frame was answered. The pump's answer condition is the one completion, and it covers both halves.
 */
TEST(RenderEngineTest, WaitingForASubmittedNumberWaitsThroughItsContentHalf)
{
    for (const FrameThreading mode : { FrameThreading::Inline, FrameThreading::EngineThread }) {
        auto backend = vn::make_shared<MockBackend>();
        auto engine  = vn::make_shared<RenderEngine>();
        engine->setDevice(backend);
        ASSERT_TRUE(engine->initialize());

        auto     camera      = vn::make_shared<Camera>();
        auto     unpublished = vn::make_shared<Scene>();
        PassDesc pass_desc;
        pass_desc.camera  = camera;
        pass_desc.content = unpublished;
        ASSERT_NE(vn::test::applyPassForTest(engine, std::move(pass_desc), 0), nullptr);

        std::mutex              gate;
        std::condition_variable changed;
        bool                    inside   = false;
        bool                    released = false;
        engine->setDiagnosticSink([&](const RenderDiagnostic& diagnostic) {
            if (diagnostic.code != u8"engine.compile.unpublished_scene") {
                return;
            }
            std::unique_lock<std::mutex> lock(gate);
            inside = true;
            changed.notify_all();
            changed.wait(lock, [&]() { return released; });
        });

        if (mode == FrameThreading::EngineThread) {
            ASSERT_EQ(engine->setFrameThreading(mode).status, FrameThreadingOutcome::Status::Applied);
        }

        FrameCallOutcome outcome{};
        std::thread      driver([&]() { outcome = engine->frame(); });
        {
            std::unique_lock<std::mutex> lock(gate);
            ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&]() { return inside; }))
                << "the compile is inside its content half and has a frame number";
        }

        std::atomic<bool> waiting{ true };
        std::atomic<bool> answered{ false };
        std::thread       waiter([&]() {
            answered = engine->waitForFrame(1U, std::chrono::milliseconds(5000));
            waiting  = false;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        EXPECT_TRUE(waiting.load()) << "a numbered frame is pending through its content half (" << static_cast<int>(mode) << ")";

        {
            const std::lock_guard<std::mutex> lock(gate);
            released = true;
        }
        changed.notify_all();
        driver.join();
        waiter.join();
        EXPECT_EQ(outcome.status, mode == FrameThreading::Inline ? FrameCallOutcome::Status::Ran : FrameCallOutcome::Status::Submitted);
        EXPECT_TRUE(answered.load()) << "the wait ends when the frame is answered (" << static_cast<int>(mode) << ")";
        EXPECT_TRUE(engine->waitForFrame(1U));
        EXPECT_EQ(engine->presentRecord().frame, 1U);
        EXPECT_EQ(engine->presentRecord().outcome, PresentOutcome::Presented);

        engine->setDiagnosticSink({});
        engine->setFrameThreading(FrameThreading::Inline);
        engine->shutdown();
    }
}
