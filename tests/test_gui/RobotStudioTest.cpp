// The RobotStudio product's one 3D view: both documents reach the scene through the same conversion, the picture is
// posed by the document's state, and selection/visibility are view state that survives a rebuild.
//
// These cases do not load the plugin: the view, the builder and the two documents are header-only, so including them
// drives exactly the code `RobotStudioPlugin::load()` registers (the payload metadata comes from the plugin's own
// `RobotPayloads.cpp`, linked into this target for the same reason MeshStudio's is).

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

#include <QString>

#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/PositionAttitudeTransform.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/models/Box.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/Visual.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <vine/windowing/InputEvent.hpp>
#include <robotstudio/kit/Load.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "DeviceDocument.hpp"
#include "RobotJointPanel.hpp"
#include "RobotOpeners.hpp"
#include "RobotPayloads.hpp"
#include "RobotPropertiesPanel.hpp"
#include "RobotRenderView.hpp"
#include "RobotStructurePanel.hpp"
#include "SceneDocument.hpp"

namespace
{

constexpr const char8_t* kDeviceType = robotstudio::DeviceDocument::kTypeId;
constexpr const char8_t* kSceneType  = robotstudio::SceneDocument::kTypeId;

/// A document that is NOT a robot document: the factory has to refuse it rather than guess.
class OtherDocument final : public vn::appfw::Document {
  public:
    vn::String typeId() const override
    {
        return vn::String(u8"other");
    }

    vn::String title() const override
    {
        return vn::String(u8"other");
    }

    bool isDirty() const override
    {
        return false;
    }
};

/// The two type ids, as the plugin registers them (the opener needs a registered type).
bool registerRobotTypes(vn::appfw::DocumentManager& documents)
{
    vn::appfw::DocumentTypeRegistration device;
    device.type_id      = kDeviceType;
    device.display_name = vn::String(u8"Device");

    vn::appfw::DocumentTypeRegistration scene;
    scene.type_id      = kSceneType;
    scene.display_name = vn::String(u8"Scene");

    return documents.registerType(device) && documents.registerType(scene);
}

/// The two loaded-payload openers: the same header-only functions the plugin registers.
bool registerRobotOpeners(vn::appfw::DocumentManager& documents)
{
    return documents.registerOpener<robotstudio::LoadedDevicePayload>({
             .type_id = kDeviceType,
             .open = [](const robotstudio::LoadedDevicePayload& payload) -> vn::appfw::Document* {
                 return robotstudio::openLoadedDevicePayload(payload);
             },
           }) &&
           documents.registerOpener<robotstudio::LoadedWorkcellPayload>({
             .type_id = kSceneType,
             .open = [](const robotstudio::LoadedWorkcellPayload& payload) -> vn::appfw::Document* {
                 return robotstudio::openLoadedWorkcellPayload(payload);
             },
           });
}

/// One rigid object with one box visual, at the world frame.
std::shared_ptr<vn::robotics::workcell::Workcell> cellWithOnePart(const char8_t* name)
{
    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));

    auto object = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(name));
    vn::robotics::workcell::Visual visual;
    visual.setShape(vn::make_intrusive<vn::models::Box>(1.0f, 1.0f, 1.0f));
    object->body().visuals().push_back(visual);

    const auto added = robotstudio::kit::addRigidObject(*cell, std::move(object));
    EXPECT_TRUE(added.ok);
    return cell;
}

/// Opens a scene document without making it current (a caller may still change what the picture will show).
robotstudio::SceneDocument* openSceneDocument(vn::appfw::DocumentManager& documents, std::shared_ptr<vn::robotics::workcell::Workcell> cell,
                                              vn::String name)
{
    robotstudio::LoadedWorkcellPayload payload;
    payload.display_name = std::move(name);
    payload.workcell     = std::move(cell);
    return dynamic_cast<robotstudio::SceneDocument*>(documents.open(&payload));
}

/// Two rigid objects, the second mounted on the first's base frame: the smallest tree the structure panel can show.
std::shared_ptr<vn::robotics::workcell::Workcell> cellWithMountedPart()
{
    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));

    auto table = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"table"));
    vn::robotics::workcell::Visual table_visual;
    table_visual.setShape(vn::make_intrusive<vn::models::Box>(2.0f, 2.0f, 0.2f));
    table->body().visuals().push_back(table_visual);
    const auto table_added = robotstudio::kit::addRigidObject(*cell, std::move(table));
    EXPECT_TRUE(table_added.ok) << table_added.reason.as_std_str();

    auto* mounted = cell->findObject(vn::String(u8"table"));
    EXPECT_NE(nullptr, mounted);

    auto part = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part"));
    vn::robotics::workcell::Visual part_visual;
    part_visual.setShape(vn::make_intrusive<vn::models::Box>(0.5f, 0.5f, 0.5f));
    part->body().visuals().push_back(part_visual);
    const auto part_added = robotstudio::kit::addRigidObject(*cell, std::move(part), mounted != nullptr ? mounted->baseFrame() : nullptr);
    EXPECT_TRUE(part_added.ok) << part_added.reason.as_std_str();
    return cell;
}

/// The first geometry leaf in a subtree.
const vn::graphics::Geometry* firstGeometry(const vn::graphics::Node& node)
{
    if (const auto* geometry = dynamic_cast<const vn::graphics::Geometry*>(&node)) {
        return geometry;
    }
    if (const auto* group = dynamic_cast<const vn::graphics::Group*>(&node)) {
        for (const auto& child : group->children()) {
            if (child != nullptr) {
                if (const auto* found = firstGeometry(*child)) {
                    return found;
                }
            }
        }
    }
    return nullptr;
}

} // namespace

TEST(RobotStudioTest, TheFactoryOnlyAcceptsRobotDocuments)
{
    OtherDocument other;
    EXPECT_EQ(nullptr, robotstudio::createRobotRenderView(other));
}

TEST(RobotStudioTest, AWorkcellReachesTheSceneAsOneNodePerObjectAndOneLeafPerVisual)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerRobotOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createRobotRenderView));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createRobotRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openSceneDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::RobotRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    EXPECT_EQ(1u, view->objectCount());
    EXPECT_EQ(1u, view->geometryCount());

    auto* control = view->renderControl();
    ASSERT_NE(nullptr, control);
    auto* scene_view = control->view();
    ASSERT_NE(nullptr, scene_view);
    const auto scene = scene_view->scene();
    ASSERT_NE(nullptr, scene);
    EXPECT_EQ(scene.get(), control->view()->scene().get()) << "the tree is attached to the control's own view";

    const auto root = scene->root();
    ASSERT_NE(nullptr, root);
    const auto* group = dynamic_cast<const vn::graphics::Group*>(root.get());
    ASSERT_NE(nullptr, group);
    ASSERT_EQ(1u, group->children().size());
    EXPECT_TRUE(vn::String(u8"part") == group->children()[0]->name()) << "the object node carries the object's name";

    const auto* part_group = dynamic_cast<const vn::graphics::Group*>(group->children()[0].get());
    ASSERT_NE(nullptr, part_group);
    ASSERT_EQ(1u, part_group->children().size()) << "one transform node per visual";
    const auto* visual_group = dynamic_cast<const vn::graphics::Group*>(part_group->children()[0].get());
    ASSERT_NE(nullptr, visual_group) << "a visual is placed by its own transform node";
    ASSERT_EQ(1u, visual_group->children().size());
    EXPECT_NE(nullptr, dynamic_cast<const vn::graphics::Geometry*>(visual_group->children()[0].get()))
      << "the visual's shape became a geometry leaf";

    EXPECT_TRUE(scene->hasLights()) << "a view brings its own lights; without them the scene draws flat";
    EXPECT_FALSE(document->isDirty()) << "building a picture is not an edit";
}

TEST(RobotStudioTest, AWorkcellWithNoObjectsDrawsNothing)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerRobotOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createRobotRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto* document = openSceneDocument(documents, std::make_shared<vn::robotics::workcell::Workcell>(), vn::String(u8"empty"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::RobotRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    EXPECT_EQ(0u, view->objectCount());
    EXPECT_EQ(0u, view->geometryCount());
    ASSERT_NE(nullptr, view->renderControl());
    ASSERT_NE(nullptr, view->renderControl()->view());
    const auto root = view->renderControl()->view()->scene()->root();
    if (root != nullptr) {
        const auto* group = dynamic_cast<const vn::graphics::Group*>(root.get());
        ASSERT_NE(nullptr, group);
        EXPECT_TRUE(group->children().empty()) << "nothing is drawn, so the tree has no object nodes";
    }
}

TEST(RobotStudioTest, ADeviceReachesTheSceneAsLinksPosedByItsState)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerRobotOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createRobotRenderView));

    // The committed asset is a PACKAGE that happens to carry a `.vdev` name (the io test opens it with loadPkg), so
    // the case copies it to the extension the product's package door is named after and reads it the real way.
    const std::filesystem::path asset = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.vdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-posed-device.vdevpkg";
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    auto read = robotstudio::kit::readDeviceFile(package);
    ASSERT_NE(nullptr, read.device.get()) << read.reason.as_std_str();
    auto device = std::shared_ptr<vn::robotics::workcell::Device>(std::move(read.device));

    robotstudio::LoadedDevicePayload payload;
    payload.display_name = vn::String(u8"robot");
    payload.device       = device;
    auto* document       = dynamic_cast<robotstudio::DeviceDocument*>(documents.open(&payload));
    ASSERT_NE(nullptr, document);

    // Pose the device BEFORE it becomes current: the picture is built from the state as it is, and a device's joint
    // values are view state that no file change announces (2.7).
    auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(device.get());
    ASSERT_NE(nullptr, motion);
    vn::robotics::kinematics::Q q = motion->lowerBounds();
    ASSERT_FALSE(q.empty());
    for (std::size_t joint = 0; joint < q.size(); ++joint) {
        q[joint] = motion->lowerBounds()[joint] + 0.37 * (motion->upperBounds()[joint] - motion->lowerBounds()[joint]);
    }
    const auto posed = robotstudio::kit::applyQ(*motion, q, document->state());
    ASSERT_TRUE(posed.ok) << posed.reason.as_std_str();
    EXPECT_TRUE(posed.changed);

    ASSERT_TRUE(documents.setCurrent(document));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               view = dynamic_cast<robotstudio::RobotRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    EXPECT_EQ(1u, view->objectCount()) << "a device document is one object, drawn link by link";
    EXPECT_GT(view->geometryCount(), 0u) << "the device's visuals reach the scene";

    const auto scene = view->renderControl()->view()->scene();
    ASSERT_NE(nullptr, scene);
    const auto root = scene->root();
    ASSERT_NE(nullptr, root);
    const auto* root_group = dynamic_cast<const vn::graphics::Group*>(root.get());
    ASSERT_NE(nullptr, root_group);
    ASSERT_EQ(1u, root_group->children().size());

    const auto* device_group = dynamic_cast<const vn::graphics::Group*>(root_group->children()[0].get());
    ASSERT_NE(nullptr, device_group);
    ASSERT_FALSE(device_group->children().empty()) << "a posed device draws its links";

    // Every link node's transform IS the link's pose in the device base frame, asked from the document's state.
    vn::robotics::kinematics::State unposed;
    unposed.setup(device->baseFrame());
    std::size_t checked = 0;
    for (const auto& child : device_group->children()) {
        const auto* transform = dynamic_cast<const vn::graphics::PositionAttitudeTransform*>(child.get());
        ASSERT_NE(nullptr, transform) << "a link is placed by a transform node";
        const vn::robotics::workcell::Link* link = nullptr;
        for (const vn::raw_ptr<vn::robotics::workcell::Link> candidate : device->links()) {
            if (candidate != nullptr && candidate->name() == child->name()) {
                link = candidate;
                break;
            }
        }
        ASSERT_NE(nullptr, link) << "a link node is named after its link";
        vn::graphics::PositionAttitudeTransform expected;
        expected.setTransform(
          vn::robotics::kinematics::Frame::frameInFrame(link->baseFrame(), device->baseFrame(), document->state()));
        EXPECT_TRUE(transform->matrix().isEqual(expected.matrix(), 1.0e-9)) << "draws the pose, not the definition";
        ++checked;
    }
    EXPECT_GT(checked, 0u);

    // The pose really came from the state: at least one link lands somewhere else than it would at q = 0.
    bool any_moved = false;
    for (const auto& child : device_group->children()) {
        const auto* transform = dynamic_cast<const vn::graphics::PositionAttitudeTransform*>(child.get());
        if (transform == nullptr) {
            continue;
        }
        for (const vn::raw_ptr<vn::robotics::workcell::Link> candidate : device->links()) {
            if (candidate == nullptr || candidate->name() != child->name()) {
                continue;
            }
            vn::graphics::PositionAttitudeTransform zero;
            zero.setTransform(
              vn::robotics::kinematics::Frame::frameInFrame(candidate->baseFrame(), device->baseFrame(), unposed));
            if (!transform->matrix().isEqual(zero.matrix(), 1.0e-9)) {
                any_moved = true;
            }
            break;
        }
    }
    EXPECT_TRUE(any_moved) << "the picture is posed by the document's state, not by the definition";
    EXPECT_FALSE(document->isDirty()) << "a device pose is view state and never dirties the definition";
}

TEST(RobotStudioTest, AClickSelectsTheObjectUnderTheCursorAndHighlightsIt)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerRobotOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createRobotRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openSceneDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::RobotRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* control    = view->renderControl();
    auto* scene_view = control != nullptr ? control->view() : nullptr;
    ASSERT_NE(nullptr, scene_view);

    // The camera and the viewport are fixed by the case: this checks picking and the highlight, not how the view aims
    // itself (that is fitToScreen's).
    auto* camera = scene_view->camera();
    ASSERT_NE(nullptr, camera);
    camera->lookAt(vn::math::Vec3d(0.0, 0.0, 7.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(30.0, 0.1, 100.0);
    camera->setAspect(1.0);
    scene_view->resize(400, 400, 1.0);

    ASSERT_NE(nullptr, scene_view->tool()) << "the view hands clicks back to itself";
    EXPECT_NE(nullptr, dynamic_cast<robotstudio::RobotPickTool*>(scene_view->tool()));

    const auto scene = scene_view->scene();
    ASSERT_NE(nullptr, scene);
    const auto root = scene->root();
    ASSERT_NE(nullptr, root);
    auto* geometry = const_cast<vn::graphics::Geometry*>(firstGeometry(*root));
    ASSERT_NE(nullptr, geometry);
    const vn::graphics::MaterialValues* const original = geometry->material();
    ASSERT_NE(nullptr, original) << "a visual without a material gets the view's fallback";

    auto* object = document->workcell()->findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, object);
    EXPECT_EQ(nullptr, view->selectedObject());

    const auto click = [&](double x, double y) {
        vn::windowing::MouseEvent press;
        press.button  = vn::windowing::MouseButton::Left;
        press.x       = x;
        press.y       = y;
        press.pressed = true;
        scene_view->pushEvent(press);
        vn::windowing::MouseEvent release = press;
        release.pressed                   = false;
        scene_view->pushEvent(release);
    };

    click(200.0, 200.0);
    EXPECT_EQ(object, view->selectedObject()) << "the hit belongs to the object whose visual was picked";
    EXPECT_EQ(robotstudio::kNoLink, view->selectedLink()) << "a rigid object has no link";
    EXPECT_EQ(0u, view->selectedVisual());
    ASSERT_NE(nullptr, geometry->material());
    EXPECT_NE(original, geometry->material()) << "a selection has to be visible";
    const vn::graphics::MaterialValues* const highlight_material = geometry->material();
    EXPECT_GT(geometry->material()->baseColor().r, geometry->material()->baseColor().b) << "the highlight is warm";

    EXPECT_TRUE(view->frameSelection()) << "framing the selection aims the camera at its box";

    click(4.0, 4.0);
    EXPECT_EQ(nullptr, view->selectedObject()) << "a click on nothing clears the selection";
    EXPECT_EQ(original, geometry->material()) << "each leaf gets its OWN material back, not a copy";
    EXPECT_FALSE(view->frameSelection()) << "nothing to frame, nothing happens";

    click(200.0, 200.0);
    EXPECT_EQ(object, view->selectedObject());
    EXPECT_EQ(highlight_material, geometry->material()) << "the view keeps one highlight material";
}

TEST(RobotStudioTest, HidingAnObjectIsViewStateThatOutlivesARebuildAndLeavesTheDocumentClean)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerRobotOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createRobotRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openSceneDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::RobotRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* object = document->workcell()->findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, object);
    ASSERT_TRUE(view->isObjectVisible(object));

    view->setObjectVisible(object, false);
    EXPECT_FALSE(view->isObjectVisible(object));
    EXPECT_FALSE(document->isDirty()) << "how a view is looked at is not a document edit";

    const auto scene = view->renderControl()->view()->scene();
    ASSERT_NE(nullptr, scene);
    const auto node = scene->findNode(vn::String(u8"part"));
    ASSERT_NE(nullptr, node.get());
    EXPECT_FALSE(node->isVisible());

    // A real content change rebuilds the whole picture; the decision survives because it names the object, not a node.
    const auto added = robotstudio::kit::addRigidObject(
      *document->workcell(), std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"second")));
    ASSERT_TRUE(added.ok) << added.reason.as_std_str();
    ASSERT_TRUE(added.changed);
    document->commitChange();

    EXPECT_EQ(2u, view->objectCount());
    EXPECT_FALSE(view->isObjectVisible(object)) << "a rebuild keeps what the user hid";
    const auto rebuilt_scene = view->renderControl()->view()->scene();
    ASSERT_NE(nullptr, rebuilt_scene);
    const auto rebuilt_node = rebuilt_scene->findNode(vn::String(u8"part"));
    ASSERT_NE(nullptr, rebuilt_node.get());
    EXPECT_FALSE(rebuilt_node->isVisible());
    const auto new_node = rebuilt_scene->findNode(vn::String(u8"second"));
    ASSERT_NE(nullptr, new_node.get());
    EXPECT_TRUE(new_node->isVisible());
}

TEST(RobotStudioTest, TheStructurePanelListsTheSceneAndDrivesTheView)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerRobotOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createRobotRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    // The panel follows the manager, not a document: it is told about the first one like every later one.
    robotstudio::RobotStructurePanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(0, panel.rowCount()) << "no current document, no rows";

    auto* document = openSceneDocument(documents, cellWithMountedPart(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::RobotRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    // The tree is the document's: the mounted part is a child of the object that owns the frame it hangs on.
    ASSERT_EQ(2, panel.rowCount());
    EXPECT_EQ(QStringLiteral("table"), panel.rowText(0));
    EXPECT_EQ(QStringLiteral("Rigid object"), panel.rowKind(0));
    EXPECT_EQ(QStringLiteral("part"), panel.rowText(1));
    EXPECT_TRUE(panel.rowChecked(0) && panel.rowChecked(1));
    EXPECT_EQ(QStringLiteral("— (nothing selected)"), panel.selectedText());

    auto* part  = document->workcell()->findObject(vn::String(u8"part"));
    auto* table = document->workcell()->findObject(vn::String(u8"table"));
    ASSERT_NE(nullptr, part);
    ASSERT_NE(nullptr, table);

    // A row click is a selection request: the view keeps the selection, the panel follows it.
    panel.clickRow(1);
    EXPECT_EQ(part, view->selectedObject());
    EXPECT_TRUE(panel.rowSelected(1));
    EXPECT_FALSE(panel.rowSelected(0));
    EXPECT_EQ(QStringLiteral("part"), panel.selectedText());

    // The readouts are answers, not placeholders: a pose in the document's root frame and the box the view frames.
    EXPECT_NE(QStringLiteral("—"), panel.poseText());
    EXPECT_NE(QStringLiteral("—"), panel.sizeText());

    // The other direction: a selection made in the picture moves the marker, without rebuilding the rows.
    view->selectObject(table);
    EXPECT_TRUE(panel.rowSelected(0));
    EXPECT_FALSE(panel.rowSelected(1));
    EXPECT_EQ(QStringLiteral("table"), panel.selectedText());

    // A check box is the view's visibility decision, and view state never dirties the document.
    panel.toggleRow(1, false);
    EXPECT_FALSE(view->isObjectVisible(part));
    EXPECT_TRUE(view->isObjectVisible(table));
    EXPECT_FALSE(document->isDirty());
}

TEST(RobotStudioTest, ThePropertiesPanelReadsTheDocumentAndTheSelection)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerRobotOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createRobotRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::RobotPropertiesPanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(QStringLiteral("— (no current document)"), panel.valueText("Type"));

    auto* document = openSceneDocument(documents, cellWithMountedPart(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    EXPECT_EQ(QStringLiteral("scene"), panel.valueText("Type"));
    EXPECT_EQ(QStringLiteral("cell"), panel.valueText("Title"));
    EXPECT_EQ(QStringLiteral("2"), panel.valueText("Objects"));
    EXPECT_EQ(QStringLiteral("0"), panel.valueText("Devices"));
    EXPECT_EQ(QStringLiteral("2"), panel.valueText("Rigid objects"));
    EXPECT_EQ(QStringLiteral("3"), panel.valueText("Frames")) << "the root frame and one per object";
    EXPECT_FALSE(panel.fieldVisible("Name")) << "nothing is selected";

    auto* view  = dynamic_cast<robotstudio::RobotRenderView*>(host.currentView());
    auto* table = document->workcell()->findObject(vn::String(u8"table"));
    ASSERT_NE(nullptr, view);
    ASSERT_NE(nullptr, table);
    view->selectObject(table);

    EXPECT_EQ(QStringLiteral("table"), panel.valueText("Name"));
    EXPECT_EQ(QStringLiteral("Rigid object"), panel.valueText("Kind"));
    EXPECT_EQ(QStringLiteral("1"), panel.valueText("Visuals"));
    EXPECT_EQ(QStringLiteral("0"), panel.valueText("Collisions"));
    EXPECT_FALSE(panel.fieldVisible("Model")) << "a part carries no device metadata";

    view->clearSelection();
    EXPECT_FALSE(panel.fieldVisible("Name"));
    EXPECT_EQ(QStringLiteral("2"), panel.valueText("Objects")) << "the document block stays";
}

TEST(RobotStudioTest, TheJointPanelPosesADeviceWithoutDirtyingIt)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerRobotOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createRobotRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    const std::filesystem::path asset = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.vdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-joint-device.vdevpkg";
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    auto read = robotstudio::kit::readDeviceFile(package);
    ASSERT_NE(nullptr, read.device.get()) << read.reason.as_std_str();

    robotstudio::LoadedDevicePayload payload;
    payload.display_name = vn::String(u8"robot");
    payload.device       = std::shared_ptr<vn::robotics::workcell::Device>(std::move(read.device));
    auto* document       = dynamic_cast<robotstudio::DeviceDocument*>(documents.open(&payload));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::RobotRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::RobotJointPanel panel;
    panel.follow(documents, window);

    auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(document->device());
    ASSERT_NE(nullptr, motion);
    const std::size_t dof = motion->lowerBounds().size();
    ASSERT_GT(dof, 0u);
    ASSERT_EQ(1, panel.deviceCount());
    ASSERT_EQ(static_cast<int>(dof), panel.sliderCount()) << "one slider per degree of freedom";

    // The sliders start where the state is, within the slider's own resolution.
    const double resolution = (motion->upperBounds()[0] - motion->lowerBounds()[0]) / 10000.0;
    EXPECT_NEAR(0.0, panel.sliderValue(0), resolution + 1.0e-9);

    const double target = motion->lowerBounds()[0] + 0.37 * (motion->upperBounds()[0] - motion->lowerBounds()[0]);
    panel.setJointValue(0, target);

    EXPECT_NEAR(target, panel.sliderValue(0), resolution + 1.0e-9);
    const vn::robotics::kinematics::Q posed = motion->getQ(document->state());
    ASSERT_EQ(dof, posed.size());
    EXPECT_NE(0.0, posed[0]) << "the bounds are +-2*pi, so a real move cannot land on the current value";
    EXPECT_DOUBLE_EQ(panel.sliderValue(0), posed[0]);
    EXPECT_FALSE(document->isDirty()) << "`.vdevpkg` stores the definition: a pose is view state (2.7)";

    // The view re-posed the nodes it already had: every link node still IS its link's pose in the base frame.
    const auto scene = view->renderControl()->view()->scene();
    ASSERT_NE(nullptr, scene);
    const auto root = scene->root();
    ASSERT_NE(nullptr, root);
    const auto* root_group = dynamic_cast<const vn::graphics::Group*>(root.get());
    ASSERT_NE(nullptr, root_group);
    ASSERT_EQ(1u, root_group->children().size());
    const auto* device_group = dynamic_cast<const vn::graphics::Group*>(root_group->children()[0].get());
    ASSERT_NE(nullptr, device_group);
    std::size_t checked = 0;
    for (const auto& child : device_group->children()) {
        const auto* transform = dynamic_cast<const vn::graphics::PositionAttitudeTransform*>(child.get());
        ASSERT_NE(nullptr, transform);
        const vn::robotics::workcell::Link* link = nullptr;
        for (const vn::raw_ptr<vn::robotics::workcell::Link> candidate : motion->links()) {
            if (candidate != nullptr && candidate->name() == child->name()) {
                link = candidate;
                break;
            }
        }
        ASSERT_NE(nullptr, link);
        vn::graphics::PositionAttitudeTransform expected;
        expected.setTransform(
          vn::robotics::kinematics::Frame::frameInFrame(link->baseFrame(), motion->baseFrame(), document->state()));
        EXPECT_TRUE(transform->matrix().isEqual(expected.matrix(), 1.0e-9)) << "a re-pose writes the same pose a build would";
        ++checked;
    }
    EXPECT_GT(checked, 0u);
}

TEST(RobotStudioTest, TheJointPanelDirtiesASceneBecauseItsPackageStoresThePose)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerRobotOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createRobotRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    const std::filesystem::path asset = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.vdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-joint-scene.vdevpkg";
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    auto read = robotstudio::kit::readDeviceFile(package);
    ASSERT_NE(nullptr, read.device.get()) << read.reason.as_std_str();

    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));
    auto* device = cell->addObject(std::move(read.device));
    ASSERT_NE(nullptr, device);

    auto* document = openSceneDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::RobotRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::RobotJointPanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(1, panel.deviceCount());

    auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(device);
    ASSERT_NE(nullptr, motion);
    ASSERT_EQ(static_cast<int>(motion->lowerBounds().size()), panel.sliderCount());
    ASSERT_FALSE(document->isDirty());

    const double target = motion->lowerBounds()[1] + 0.37 * (motion->upperBounds()[1] - motion->lowerBounds()[1]);
    panel.setJointValue(1, target);

    EXPECT_TRUE(document->isDirty()) << "a workcell package stores joint values, so posing the scene is content";
    EXPECT_NEAR(panel.sliderValue(1), motion->getQ(document->state())[1], 1.0e-12);
    EXPECT_EQ(1u, view->objectCount()) << "the picture is rebuilt from the same state";
}
