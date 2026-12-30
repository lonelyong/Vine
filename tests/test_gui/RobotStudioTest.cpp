// The RobotStudio product's one 3D view: both documents reach the scene through the same conversion, the picture is
// posed by the document's state, and selection/visibility are view state that survives a rebuild.
//
// These cases do not load the plugin: the view, the builder and the two documents are header-only, so including them
// drives exactly the code `RobotStudioPlugin::load()` registers (the payload metadata comes from the plugin's own
// `DocumentPayloads.cpp`, linked into this target for the same reason MeshStudio's is).

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPoint>
#include <QPointF>
#include <QPushButton>
#include <QSlider>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/SelectionDomains.hpp>
#include <vine/appfw/gui/SelectionSummary.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/PositionAttitudeTransform.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Quaternion.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/workcell/Collision.hpp>
#include <vine/robotics/workcell/Coordinate.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/Scanner.hpp>
#include <vine/robotics/workcell/Visual.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <vine/windowing/InputEvent.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>
#include <robotstudio/kit/DeviceKinds.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>
#include <robotstudio/kit/Load.hpp>
#include <robotstudio/kit/ScannerEdit.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "ProductText.hpp"
#include "ProductInputForm.hpp"
#include "DeviceDocument.hpp"
#include "DeviceInfoPanel.hpp"
#include "TeachingPanel.hpp"
#include "LinkInfoPanel.hpp"
#include "LinkListPanel.hpp"
#include "MaterialListPanel.hpp"
#include "CloseQuestion.hpp"
#include "DocumentOpeners.hpp"
#include "DocumentPayloads.hpp"
#include "SceneObjectInfoPanel.hpp"
#include "SceneObjectPosePanel.hpp"
#include "SceneRenderView.hpp"
#include "SceneObjectTreePanel.hpp"
#include "WorkcellDocument.hpp"
#include "commands/AddCoordinateCommand.hpp"
#include "commands/AddLinkCommand.hpp"
#include "commands/AddCollisionCommand.hpp"
#include "commands/AddDeviceCommand.hpp"
#include "commands/AddVisualCommand.hpp"
#include "commands/AddMaterialCommand.hpp"
#include "commands/AddRigidObjectCommand.hpp"
#include "commands/AssignVisualMaterialCommand.hpp"
#include "commands/MountObjectCommand.hpp"
#include "commands/OpenDocumentCommand.hpp"
#include "commands/ReloadRoboticsDocumentCommand.hpp"
#include "commands/RemoveLinkCommand.hpp"
#include "commands/RemoveCollisionCommand.hpp"
#include "commands/RemoveVisualCommand.hpp"
#include "commands/RemoveMaterialCommand.hpp"
#include "commands/RemoveObjectCommand.hpp"
#include "commands/RenameLinkCommand.hpp"
#include "commands/RenameObjectCommand.hpp"
#include "commands/SetJointCommand.hpp"
#include "commands/SetLinkParentCommand.hpp"
#include "commands/SetMaterialColorCommand.hpp"
#include "commands/SetCollisionCommand.hpp"
#include "commands/SetVisualCommand.hpp"
#include "commands/SetHomeCommand.hpp"

#include "RoboticsDocumentTypes.hpp"
#include "commands/CreateDeviceCommand.hpp"
#include "commands/CreateDocumentSupport.hpp"
#include "commands/CreateSceneCommand.hpp"

namespace
{

constexpr const char8_t* kDeviceType = robotstudio::DeviceDocument::kTypeId;
constexpr const char8_t* kSceneType  = robotstudio::WorkcellDocument::kTypeId;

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

/// Registers the product's two document types, each with the creation factory the plugin installs: the same function
/// the plugin's `load()` calls, so "a new definition starts as one base link" and "a kind is a creation choice" are
/// pinned against the code that runs, not against a copy of it.
bool registerRobotTypes(vn::appfw::DocumentManager& documents)
{
    robotstudio::installRobotStudioDocumentTypes(documents);
    return documents.isTypeRegistered(vn::String(kDeviceType)) &&
           documents.isTypeRegistered(vn::String(kSceneType));
}

/// The openers that build a document from a payload: the same function the plugin's `load()` calls.
bool registerDocumentOpeners(vn::appfw::DocumentManager& documents)
{
    robotstudio::installRobotStudioOpeners(documents);
    for (const vn::appfw::DocumentOpenerInfo& opener : documents.openers()) {
        if (opener.type_id == vn::String(kDeviceType)) {
            return true;
        }
    }
    return false;
}

/// One rigid object with one box visual, at the world frame.
std::shared_ptr<vn::robotics::workcell::Workcell> cellWithOnePart(const char8_t* name)
{
    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));

    auto object = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(name));
    vn::robotics::workcell::Visual visual;
    visual.setShape(vn::make_shared<vn::models::Box>(1.0f, 1.0f, 1.0f));
    object->visuals().push_back(visual);

    const auto added = robotstudio::kit::addRigidObject(*cell, std::move(object));
    EXPECT_TRUE(added.ok);
    return cell;
}

/// Opens a scene document without making it current (a caller may still change what the picture will show).
robotstudio::WorkcellDocument* openWorkcellDocument(vn::appfw::DocumentManager& documents, std::shared_ptr<vn::robotics::workcell::Workcell> cell,
                                              vn::String name)
{
    robotstudio::LoadedWorkcellPayload payload;
    payload.display_name = std::move(name);
    payload.workcell     = std::move(cell);
    return dynamic_cast<robotstudio::WorkcellDocument*>(documents.open(&payload));
}

/// Two rigid objects, the second mounted on the first's base frame: the smallest tree the structure panel can show.
std::shared_ptr<vn::robotics::workcell::Workcell> cellWithMountedPart()
{
    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));

    auto table = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"table"));
    vn::robotics::workcell::Visual table_visual;
    table_visual.setShape(vn::make_shared<vn::models::Box>(2.0f, 2.0f, 0.2f));
    table->visuals().push_back(table_visual);
    const auto table_added = robotstudio::kit::addRigidObject(*cell, std::move(table));
    EXPECT_TRUE(table_added.ok) << table_added.reason.as_std_str();

    auto* mounted = cell->findObject(vn::String(u8"table"));
    EXPECT_NE(nullptr, mounted);

    auto part = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"part"));
    vn::robotics::workcell::Visual part_visual;
    part_visual.setShape(vn::make_shared<vn::models::Box>(0.5f, 0.5f, 0.5f));
    part->visuals().push_back(part_visual);
    const auto part_added = robotstudio::kit::addRigidObject(*cell, std::move(part), mounted != nullptr ? mounted->baseFrame() : nullptr);
    EXPECT_TRUE(part_added.ok) << part_added.reason.as_std_str();
    return cell;
}

/// A scene holding one motion device: the `manipulator` kind with the given links appended, under one workcell.
std::shared_ptr<vn::robotics::workcell::Workcell> cellWithRobot(const char8_t*                      name,
                                                                const std::vector<robotstudio::kit::LinkSpec>& links)
{
    const robotstudio::kit::DeviceKindInfo* kind = robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    EXPECT_NE(nullptr, kind) << "the catalogue carries a manipulator";
    if (kind == nullptr) {
        return std::make_shared<vn::robotics::workcell::Workcell>();
    }
    std::unique_ptr<vn::robotics::workcell::Device> device = kind->create(vn::String(name));
    EXPECT_NE(nullptr, device.get());
    if (device == nullptr) {
        return std::make_shared<vn::robotics::workcell::Workcell>();
    }
    for (const robotstudio::kit::LinkSpec& spec : links) {
        robotstudio::kit::DefinitionEditResult edit = robotstudio::kit::addLink(*device, spec);
        EXPECT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
        if (edit.definition == nullptr) {
            break;
        }
        device->init(std::move(edit.definition));
    }

    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));
    cell->addObject(std::move(device));
    return cell;
}

/// A scene holding the committed IRB six-axis robot: the fixture whose Pieper solver makes end-effector teaching exact.
std::shared_ptr<vn::robotics::workcell::Workcell> cellWithIrbRobot()
{
    const std::filesystem::path asset = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    auto                        read  = robotstudio::kit::readDeviceFile(asset);
    EXPECT_NE(nullptr, read.device.get()) << read.reason.as_std_str();

    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));
    if (read.device != nullptr) {
        cell->addObject(std::move(read.device));
    }
    return cell;
}

/// A scene holding two one-axis motion devices: the smallest workcell whose teaching rows belong to two groups.
std::shared_ptr<vn::robotics::workcell::Workcell> cellWithTwoRobots(const char8_t* first, const char8_t* second)
{
    const robotstudio::kit::DeviceKindInfo* kind = robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    EXPECT_NE(nullptr, kind) << "the catalogue carries a manipulator";

    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));
    if (kind == nullptr) {
        return cell;
    }
    for (const char8_t* name : { first, second }) {
        std::unique_ptr<vn::robotics::workcell::Device> device = kind->create(vn::String(name));
        EXPECT_NE(nullptr, device.get());
        if (device == nullptr) {
            continue;
        }
        robotstudio::kit::LinkSpec spec;
        spec.name   = vn::String(u8"arm");
        spec.parent = vn::String(u8"base");
        spec.joint  = robotstudio::kit::LinkJoint::Revolute;
        robotstudio::kit::DefinitionEditResult edit = robotstudio::kit::addLink(*device, spec);
        EXPECT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
        if (edit.definition == nullptr) {
            continue;
        }
        device->init(std::move(edit.definition));
        cell->addObject(std::move(device));
    }
    return cell;
}

/// The first motion device of a workcell.
vn::robotics::workcell::MotionDevice* firstMotionDevice(vn::robotics::workcell::Workcell& cell)
{
    for (const vn::rptr<vn::robotics::workcell::SceneObject> object : cell.objects()) {
        if (auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(object)) {
            return motion;
        }
    }
    return nullptr;
}

/// X, Y, Z, roll, pitch, yaw of a transform: the values an end-effector row states.
std::array<double, 6> poseComponentsOf(const vn::math::Isometry3d& pose)
{
    const auto   rotation = vn::math::rotate3x3(pose.rotation);
    const double roll     = std::atan2(rotation(2, 1), rotation(2, 2));
    const double pitch    = std::asin(std::clamp(-rotation(2, 0), -1.0, 1.0));
    const double yaw      = std::atan2(rotation(1, 0), rotation(0, 0));
    return { pose.translation.x, pose.translation.y, pose.translation.z, roll, pitch, yaw };
}

/// Registers the product's definition commands on the application's manager: a builder panel dispatches through it.
void registerDefinitionCommands(vn::appfw::CommandManager& commands)
{
    (void)commands.registerCommand<robotstudio::AddLinkCommand>(vn::String(u8"add_link"));
    (void)commands.registerCommand<robotstudio::RenameLinkCommand>(vn::String(u8"rename_link"));
    (void)commands.registerCommand<robotstudio::RemoveLinkCommand>(vn::String(u8"remove_link"));
    (void)commands.registerCommand<robotstudio::SetJointCommand>(vn::String(u8"set_joint"));
    (void)commands.registerCommand<robotstudio::SetLinkParentCommand>(vn::String(u8"set_link_parent"));
    (void)commands.registerCommand<robotstudio::AddCollisionCommand>(vn::String(u8"add_collision"));
    (void)commands.registerCommand<robotstudio::RemoveCollisionCommand>(vn::String(u8"remove_collision"));
    (void)commands.registerCommand<robotstudio::AddVisualCommand>(vn::String(u8"add_visual"));
    (void)commands.registerCommand<robotstudio::RemoveVisualCommand>(vn::String(u8"remove_visual"));
    (void)commands.registerCommand<robotstudio::SetCollisionCommand>(vn::String(u8"set_collision"));
    (void)commands.registerCommand<robotstudio::SetVisualCommand>(vn::String(u8"set_visual"));
}

/// Registers the product's scene commands on the application's manager: the structure panel dispatches through it.
void registerSceneCommands(vn::appfw::CommandManager& commands)
{
    (void)commands.registerCommand<robotstudio::AddRigidObjectCommand>(vn::String(u8"add_rigid_object"));
    (void)commands.registerCommand<robotstudio::RenameObjectCommand>(vn::String(u8"rename_object"));
    (void)commands.registerCommand<robotstudio::RemoveObjectCommand>(vn::String(u8"remove_object"));
    (void)commands.registerCommand<robotstudio::MountObjectCommand>(vn::String(u8"mount_object"));
    (void)commands.registerCommand<robotstudio::AddDeviceCommand>(vn::String(u8"add_device"));
    (void)commands.registerCommand<robotstudio::AddCoordinateCommand>(vn::String(u8"add_coordinate"));
    (void)commands.registerCommand<robotstudio::SetHomeCommand>(vn::String(u8"set_home"));
}

/// Registers the product's material commands on the application's manager: the material panel and the link information
/// panel's Visual tab dispatch them.
void registerMaterialCommands(vn::appfw::CommandManager& commands)
{
    (void)commands.registerCommand<robotstudio::AddMaterialCommand>(vn::String(u8"add_material"));
    (void)commands.registerCommand<robotstudio::SetMaterialColorCommand>(vn::String(u8"set_material_color"));
    (void)commands.registerCommand<robotstudio::RemoveMaterialCommand>(vn::String(u8"remove_material"));
    (void)commands.registerCommand<robotstudio::AssignVisualMaterialCommand>(vn::String(u8"assign_visual_material"));
}

/// Registers the two creation verbs: a New entry binds them through the same manager a script uses.
void registerCreationCommands(vn::appfw::CommandManager& commands)
{
    (void)commands.registerCommand<robotstudio::CreateDeviceCommand>(vn::String(u8"create_device"));
    (void)commands.registerCommand<robotstudio::CreateSceneCommand>(vn::String(u8"create_scene"));
}

/// Opens the committed IRB fixture as a device document (an `.rsdev` package copied to a temp file, so nothing in a
/// case can write to the committed asset).
robotstudio::DeviceDocument* openFixtureDevice(vn::appfw::DocumentManager& documents, const char* temp_name)
{
    const std::filesystem::path asset   = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / temp_name;
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    // The product's rsdev format is the one door: it reads the package into the LoadedDevicePayload opener, and the
    // manager records the source and the format on the document.
    return dynamic_cast<robotstudio::DeviceDocument*>(
      documents.openFormat(robotstudio::DeviceDocument::kTypeId, u8"rsdev", vn::appfw::fileSource(package)));
}

/// A new scanner definition from the kit's catalogue, with one camera mount (a link on a fixed joint).
std::shared_ptr<vn::robotics::workcell::Device> scannerWithMount(const vn::String& name, const vn::String& mount)
{
    const robotstudio::kit::DeviceKindInfo* kind = robotstudio::kit::findDeviceKind(vn::String(u8"scanner"));
    EXPECT_NE(nullptr, kind) << "the catalogue carries the scanner row";
    std::shared_ptr<vn::robotics::workcell::Device> scanner(kind != nullptr ? kind->create(name) : nullptr);
    if (scanner == nullptr) {
        return scanner;
    }
    robotstudio::kit::DefinitionEditResult edit =
      robotstudio::kit::addLink(*scanner, { .name = mount, .parent = vn::String(robotstudio::kit::kBaseLinkName) });
    EXPECT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    if (edit.definition != nullptr) {
        scanner->init(std::move(edit.definition));
    }
    return scanner;
}

/// Opens a scanner document without making it current.
robotstudio::DeviceDocument* openScannerDocument(vn::appfw::DocumentManager& documents, const vn::String& name,
                                                 const vn::String& mount = vn::String(u8"camera_mount"))
{
    auto device = scannerWithMount(name, mount);
    if (device == nullptr) {
        return nullptr;
    }
    robotstudio::LoadedDevicePayload payload;
    payload.display_name = name;
    payload.device       = std::move(device);
    return dynamic_cast<robotstudio::DeviceDocument*>(documents.open(&payload));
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

TEST(RobotStudioTest, TheFactoryOnlyAcceptsRoboticsDocuments)
{
    OtherDocument other;
    EXPECT_EQ(nullptr, robotstudio::createSceneRenderView(other));
}

TEST(RobotStudioTest, AWorkcellReachesTheSceneAsOneNodePerObjectAndOneLeafPerVisual)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openWorkcellDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    EXPECT_EQ(1u, view->objectCount());
    EXPECT_EQ(1u, view->geometryCount());

    auto*      control = view->renderControl();
    ASSERT_NE(nullptr, control);
    const auto scene_view = control->view();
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

TEST(RobotStudioTest, AWorkcellWithNoObjectsShowsItsRootFrame)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto* document = openWorkcellDocument(documents, std::make_shared<vn::robotics::workcell::Workcell>(), vn::String(u8"empty"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    EXPECT_EQ(0u, view->objectCount());
    EXPECT_EQ(0u, view->geometryCount()) << "the marker is decoration, not a document visual";
    ASSERT_NE(nullptr, view->renderControl());
    ASSERT_NE(nullptr, view->renderControl()->view());
    const auto root = view->renderControl()->view()->scene()->root();
    ASSERT_NE(nullptr, root) << "an empty document still has a picture: its root frame";
    const auto* group = dynamic_cast<const vn::graphics::Group*>(root.get());
    ASSERT_NE(nullptr, group);
    ASSERT_EQ(1u, group->children().size()) << "the only child is the view's decoration, not an object node";
    EXPECT_TRUE(group->children()[0]->name() == vn::String(robotstudio::SceneRenderView::kRootFrameMarkerName));
    EXPECT_NE(nullptr, dynamic_cast<const vn::graphics::Geometry*>(group->children()[0].get()))
      << "the root frame is one coordinate-frame geometry";
}

TEST(RobotStudioTest, ANewDeviceShowsItsBaseFrameInsteadOfABlankPicture)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    const robotstudio::kit::DeviceKindInfo* kind = robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    ASSERT_NE(nullptr, kind);
    robotstudio::LoadedDevicePayload payload;
    payload.display_name = vn::String(u8"Untitled manipulator");
    payload.device       = std::shared_ptr<vn::robotics::workcell::Device>(kind->create(payload.display_name));
    ASSERT_NE(nullptr, payload.device.get());

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents.open(&payload));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    EXPECT_EQ(1u, view->objectCount()) << "the device is one object";
    EXPECT_EQ(0u, view->geometryCount()) << "a new device is one base link and no visual";

    const auto scene = view->renderControl()->view()->scene();
    ASSERT_NE(nullptr, scene);
    const auto root = scene->root();
    ASSERT_NE(nullptr, root) << "an empty device still has a picture: its base frame";
    const auto* group = dynamic_cast<const vn::graphics::Group*>(root.get());
    ASSERT_NE(nullptr, group);

    bool frame_found = false;
    for (const auto& child : group->children()) {
        ASSERT_NE(nullptr, child);
        if (child->name() == vn::String(robotstudio::SceneRenderView::kRootFrameMarkerName)) {
            frame_found = true;
            EXPECT_NE(nullptr, dynamic_cast<const vn::graphics::Geometry*>(child.get()))
              << "the base frame is one coordinate-frame geometry";
        }
    }
    EXPECT_TRUE(frame_found) << "a new device draws its base frame instead of a blank picture";
}

TEST(RobotStudioTest, ThePictureCarriesTheCornerAxisGizmo)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto* document = openWorkcellDocument(documents, std::make_shared<vn::robotics::workcell::Workcell>(), vn::String(u8"empty"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    const vn::appfw::gui::ViewerOptions options = view->renderControl()->viewerOptions();
    EXPECT_TRUE(options.recipe.gizmo_overlay) << "the recipe declares the corner axis HUD";
    EXPECT_TRUE(options.style.show_gizmo) << "the declared axis overlay is shown, not merely present";
    EXPECT_TRUE(options.recipe.view_cube_overlay) << "the recipe also declares the top-right ViewCube";
    EXPECT_TRUE(options.style.show_view_cube) << "both orientation HUDs are shown";
}

TEST(RobotStudioTest, ThePictureCarriesAFrameRateReadout)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto* document = openWorkcellDocument(documents, std::make_shared<vn::robotics::workcell::Workcell>(), vn::String(u8"empty"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    auto* control = view->renderControl();
    ASSERT_NE(nullptr, control);

    // The readout is a RECIPE fact (the area HAS it) and its visibility a STYLE one, exactly like the corner gizmo - so
    // the product states both at construction and a host may hide it later without rebuilding the chain.
    const vn::appfw::gui::ViewerOptions options = control->viewerOptions();
    EXPECT_TRUE(options.recipe.stats_overlay) << "the recipe declares the frame-rate readout";
    EXPECT_TRUE(options.style.show_stats) << "the declared readout is shown, not merely present";

    // And it reaches the picture: the chain the control built carries the readout's pass under the recipe's role name,
    // which is the only way to address it (an overlay has no accessor of its own).
    const vn::String stats_role(vn::graphics::BuiltinPipeline::kStatsRole);
    const auto       scene_view = control->view();
    ASSERT_NE(nullptr, scene_view);
    const auto pipeline = scene_view->chain();
    ASSERT_NE(nullptr, pipeline) << "a displayed document has its chain";
    EXPECT_TRUE(pipeline->isPassEnabled(stats_role)) << "the frame rate is drawn, not only declared";
}

TEST(RobotStudioTest, ADeviceReachesTheSceneAsLinksPosedByItsState)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    // The committed fixture is an `.rsdev` package; the case copies it to a temp file so nothing here can write to
    // the committed asset.
    const std::filesystem::path asset = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-posed-device.rsdev";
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
    auto*                               view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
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
        for (const vn::rptr<vn::robotics::workcell::Link> candidate : device->links()) {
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
        for (const vn::rptr<vn::robotics::workcell::Link> candidate : device->links()) {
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
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openWorkcellDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto*      control = view->renderControl();
    const auto scene_view = control != nullptr ? control->view() : vn::sptr<vn::graphics::SceneView>{};
    ASSERT_NE(nullptr, scene_view);

    // The camera and the viewport are fixed by the case: this checks picking and the highlight, not how the view aims
    // itself (that is fitToScreen's).
    const auto camera = scene_view->camera();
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
    const auto original = geometry->material();
    ASSERT_FALSE(original.empty()) << "a visual without a material gets the view's fallback";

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
    ASSERT_FALSE(geometry->material().empty());
    EXPECT_NE(original, geometry->material()) << "a selection has to be visible";
    const auto highlight_material = geometry->material();
    EXPECT_GT(geometry->material().resolved().base_color.r, geometry->material().resolved().base_color.b)
        << "the highlight is warm";

    EXPECT_TRUE(view->frameSelection()) << "framing the selection aims the camera at its box";

    click(4.0, 4.0);
    EXPECT_EQ(nullptr, view->selectedObject()) << "a click on nothing clears the selection";
    EXPECT_EQ(original, geometry->material()) << "each leaf gets its OWN material back, not a copy";
    EXPECT_FALSE(view->frameSelection()) << "nothing to frame, nothing happens";

    click(200.0, 200.0);
    EXPECT_EQ(object, view->selectedObject());
    EXPECT_EQ(highlight_material, geometry->material()) << "the view keeps one highlight material";

    // A rigid object has no link: selecting it in Link mode falls back to its owning object and switches the domain
    // through the shared group rule.
    view->setActiveDomain(robotstudio::SelectionDomain::Link);
    EXPECT_TRUE(view->selectedObjects().empty());
    click(200.0, 200.0);
    EXPECT_EQ(view->activeDomain(), robotstudio::SelectionDomain::Object);
    EXPECT_EQ(object, view->selectedObject());
}

TEST(RobotStudioTest, LinkSelectionHighlightsOnlyThatLinksLeaves)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-link-highlight.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    const auto scene = view->renderControl()->view()->scene();
    ASSERT_NE(nullptr, scene);

    auto* device = document->device();
    const auto links = device->links();

    std::uint32_t first_link = robotstudio::kNoLink;
    std::uint32_t second_link = robotstudio::kNoLink;
    const vn::graphics::Geometry* first_geometry = nullptr;
    const vn::graphics::Geometry* second_geometry = nullptr;
    for (std::uint32_t index = 0; index < links.size(); ++index) {
        if (links[index] == nullptr) {
            continue;
        }
        const auto node = scene->findNode(links[index]->name());
        if (node.get() == nullptr) {
            continue;
        }
        const auto* geometry = firstGeometry(*node);
        if (geometry == nullptr) {
            continue;
        }
        if (first_link == robotstudio::kNoLink) {
            first_link    = index;
            first_geometry = geometry;
        }
        else {
            second_link    = index;
            second_geometry = geometry;
            break;
        }
    }
    ASSERT_NE(robotstudio::kNoLink, first_link);
    ASSERT_NE(robotstudio::kNoLink, second_link) << "the fixture carries visuals on more than one link";

    const auto first_original  = first_geometry->material();
    const auto second_original = second_geometry->material();

    view->selectLink(device, first_link);
    EXPECT_NE(first_original, first_geometry->material()) << "the selected link is highlighted";
    EXPECT_EQ(second_original, second_geometry->material()) << "another link keeps its own material";

    view->clearSelection();
    EXPECT_EQ(first_original, first_geometry->material());
    EXPECT_EQ(second_original, second_geometry->material());

    view->selectObject(device);
    EXPECT_NE(first_original, first_geometry->material()) << "a whole-object selection covers every link";
    EXPECT_NE(second_original, second_geometry->material());
}

TEST(RobotStudioTest, TheViewOffersObjectAndLinkDomainsAndMirrorsTheSelectionInItsAbilities)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openWorkcellDocument(documents, cellWithIrbRobot(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* domains = dynamic_cast<vn::appfw::gui::SelectionDomains*>(view);
    ASSERT_NE(nullptr, domains);
    const std::span<const vn::appfw::gui::SelectionDomainOption> options = domains->selectionDomains();
    ASSERT_EQ(options.size(), 2u);
    EXPECT_EQ(options[0].id, vn::String(u8"object"));
    EXPECT_EQ(options[1].id, vn::String(u8"link"));
    EXPECT_EQ(options[0].label, vn::appfw::translate(u8"robotstudio", u8"Object"));
    EXPECT_EQ(options[1].label, vn::appfw::translate(u8"robotstudio", u8"Link"));
    EXPECT_FALSE(options[0].icon.isNull());
    EXPECT_FALSE(options[1].icon.isNull());
    EXPECT_EQ(domains->activeSelectionDomain(), vn::String(u8"object"));

    auto* summary = dynamic_cast<vn::appfw::gui::SelectionSummary*>(view);
    ASSERT_NE(nullptr, summary);
    auto* motion = firstMotionDevice(*document->workcell());
    ASSERT_NE(nullptr, motion);
    ASSERT_GT(motion->links().size(), 1u);

    std::vector<vn::String> active_domains;
    auto domain_connection = domains->activeSelectionDomainChanged.connect(
      [&active_domains](vn::appfw::gui::SelectionDomains& sender, vn::EventArgs&) {
          active_domains.push_back(sender.activeSelectionDomain());
      });
    int summary_events = 0;
    auto summary_connection = summary->selectionSummaryChanged.connect(
      [&summary_events](vn::appfw::gui::SelectionSummary&, vn::EventArgs&) { ++summary_events; });

    view->selectObject(motion);
    EXPECT_EQ(view->selectedObject(), motion);
    EXPECT_TRUE(view->selectedLinks().empty());
    EXPECT_EQ(summary->selectionSummary(), motion->name());
    EXPECT_EQ(summary_events, 1);

    // Switching the domain clears the whole-object selection and announces the choice through the ability event.
    EXPECT_TRUE(domains->setActiveSelectionDomain(u8"link"));
    EXPECT_EQ(view->activeDomain(), robotstudio::SelectionDomain::Link);
    ASSERT_EQ(active_domains.size(), 1u);
    EXPECT_EQ(active_domains.back(), vn::String(u8"link"));
    EXPECT_TRUE(view->selectedObjects().empty());
    EXPECT_EQ(summary->selectionSummary(), vn::String()) << "no selection in the new domain";

    view->selectLink(motion, 1u);
    EXPECT_EQ(view->selectedLink(), 1u);
    EXPECT_EQ(view->selectedObject(), motion) << "panels still address the link's device";
    ASSERT_NE(nullptr, motion->links()[1]);
    EXPECT_EQ(summary->selectionSummary(), motion->links()[1]->name());
    EXPECT_TRUE(summary_events >= 2);

    // The menu/action contract: an unknown id is refused without changing the active domain, and keys 1/2 read the
    // same ordered table.
    EXPECT_FALSE(domains->setActiveSelectionDomain(vn::String(u8"face")));
    EXPECT_EQ(view->activeDomain(), robotstudio::SelectionDomain::Link);
    EXPECT_TRUE(domains->setActiveSelectionDomain(u8"link")) << "already active is a successful no-op";
    EXPECT_EQ(active_domains.size(), 1u);

    const auto scene_view = view->renderControl()->view();
    ASSERT_NE(nullptr, scene_view);
    vn::windowing::KeyEvent key;
    key.pressed = true;
    key.code    = vn::windowing::KeyCode::D1;
    scene_view->pushEvent(key);
    EXPECT_EQ(view->activeDomain(), robotstudio::SelectionDomain::Object);
    EXPECT_EQ(active_domains.size(), 2u);
    EXPECT_EQ(active_domains.back(), vn::String(u8"object"));
    key.code = vn::windowing::KeyCode::D2;
    scene_view->pushEvent(key);
    EXPECT_EQ(view->activeDomain(), robotstudio::SelectionDomain::Link);
    EXPECT_EQ(active_domains.size(), 3u);
    EXPECT_EQ(active_domains.back(), vn::String(u8"link"));
}

TEST(RobotStudioTest, HidingAnObjectIsViewStateThatOutlivesARebuildAndLeavesTheDocumentClean)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);

    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openWorkcellDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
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

TEST(RobotStudioTest, TheSceneObjectTreePanelListsTheSceneAndDrivesTheView)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    // The panel follows the manager, not a document: it is told about the first one like every later one.
    robotstudio::SceneObjectTreePanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(0, panel.rowCount()) << "no current document, no rows";

    auto* document = openWorkcellDocument(documents, cellWithMountedPart(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    // The tree is the scene's: the world frame is its root row, and the mounted part hangs under the object that owns
    // the frame it is mounted on.
    ASSERT_EQ(3, panel.rowCount());
    EXPECT_EQ(QStringLiteral("world"), panel.rowText(0));
    EXPECT_EQ(QStringLiteral("World"), panel.rowKind(0));
    EXPECT_FALSE(panel.rowChecked(0)) << "the world frame is not a scene object to hide";
    EXPECT_EQ(QStringLiteral("table"), panel.rowText(1));
    EXPECT_EQ(QStringLiteral("Rigid object"), panel.rowKind(1));
    EXPECT_EQ(QStringLiteral("part"), panel.rowText(2));
    EXPECT_TRUE(panel.rowChecked(1) && panel.rowChecked(2));
    EXPECT_EQ(QString(), panel.messageText()) << "a scene's tree speaks for itself";

    auto* part  = document->workcell()->findObject(vn::String(u8"part"));
    auto* table = document->workcell()->findObject(vn::String(u8"table"));
    ASSERT_NE(nullptr, part);
    ASSERT_NE(nullptr, table);

    // A row click is a selection request: the view keeps the selection, the panel follows it.
    panel.clickRow(2);
    EXPECT_EQ(part, view->selectedObject());
    EXPECT_TRUE(panel.rowSelected(2));
    EXPECT_FALSE(panel.rowSelected(1));

    // The world row is the tree's root, not an object: clicking it names nothing to select.
    panel.clickRow(0);
    EXPECT_EQ(part, view->selectedObject()) << "the world row is not a pickable object";

    // The other direction: a selection made in the picture moves the marker, without rebuilding the rows.
    view->selectObject(table);
    EXPECT_TRUE(panel.rowSelected(1));
    EXPECT_FALSE(panel.rowSelected(2));

    // A check box is the view's visibility decision, and view state never dirties the document.
    panel.toggleRow(2, false);
    EXPECT_FALSE(view->isObjectVisible(part));
    EXPECT_TRUE(view->isObjectVisible(table));
    EXPECT_FALSE(document->isDirty());
}

TEST(RobotStudioTest, TheStructurePanelIsASceneSurface)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::SceneObjectTreePanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(0, panel.rowCount()) << "no current document, no rows";
    EXPECT_EQ(QStringLiteral("— (no current document)"), panel.messageText());

    auto* document = openFixtureDevice(documents, "robotstudio-structure-device.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    // A device definition owns no workcell, so it has no object tree: the panel states that instead of listing a chain
    // the link list already shows.
    EXPECT_EQ(0, panel.rowCount());
    EXPECT_EQ(QStringLiteral("The object tree belongs to a scene, and a device definition holds no scene objects"),
              panel.messageText());
}

TEST(RobotStudioTest, TheSceneObjectInfoPanelReadsTheDocumentAndTheSelection)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::SceneObjectInfoPanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(QStringLiteral("— (no current document)"), panel.valueText("Type"));

    auto* document = openWorkcellDocument(documents, cellWithMountedPart(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    EXPECT_EQ(QStringLiteral("scene"), panel.valueText("Type"));
    EXPECT_EQ(QStringLiteral("cell"), panel.valueText("Title"));
    EXPECT_EQ(QStringLiteral("2"), panel.valueText("Objects"));
    EXPECT_EQ(QStringLiteral("0"), panel.valueText("Devices"));
    EXPECT_EQ(QStringLiteral("2"), panel.valueText("Rigid objects"));
    EXPECT_EQ(QStringLiteral("3"), panel.valueText("Frames")) << "the root frame and one per object";
    EXPECT_FALSE(panel.fieldVisible("Name")) << "nothing is selected";

    auto* view  = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    auto* table = document->workcell()->findObject(vn::String(u8"table"));
    ASSERT_NE(nullptr, view);
    ASSERT_NE(nullptr, table);
    view->selectObject(table);

    EXPECT_EQ(QStringLiteral("table"), panel.valueText("Name"));
    EXPECT_EQ(QStringLiteral("Rigid object"), panel.valueText("Kind"));
    EXPECT_EQ(QStringLiteral("1"), panel.valueText("Visuals"));
    EXPECT_EQ(QStringLiteral("0"), panel.valueText("Collisions"));

    view->clearSelection();
    EXPECT_FALSE(panel.fieldVisible("Name"));
    EXPECT_EQ(QStringLiteral("2"), panel.valueText("Objects")) << "the document block stays";
}

TEST(RobotStudioTest, TheDeviceInformationPanelEditsTheDefinitionThroughTheDocument)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::DeviceInfoPanel panel;
    panel.follow(documents, window);
    EXPECT_FALSE(panel.editable()) << "no document, no definition to edit";
    EXPECT_TRUE(panel.fieldText("Name").isEmpty());

    auto* document = openFixtureDevice(documents, "robotstudio-metadata-device.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));
    ASSERT_NE(nullptr, document->device());
    auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(document->device());
    ASSERT_NE(nullptr, motion);

    // The page states the definition's own facts; the ID and the recorded solver are the fixture's.
    EXPECT_TRUE(panel.editable());
    EXPECT_EQ(robotstudio::productText(document->device()->metadata().name), panel.fieldText("Name"));
    EXPECT_TRUE(panel.ikFieldVisible()) << "a motion device records a solver preference";
    EXPECT_EQ(static_cast<int>(vn::robotics::kinematics::IKSolverType::Pieper), panel.ikTypeIndex());

    // A finished field is one definition install: the document carries the edit and becomes dirty.
    panel.putFieldText("Name", QStringLiteral("R-2000"));
    panel.putFieldText("Version", QStringLiteral("7"));
    panel.commitFields();
    EXPECT_TRUE(document->device()->metadata().name == vn::String(u8"R-2000"));
    EXPECT_TRUE(document->device()->metadata().version == vn::String(u8"7"));
    EXPECT_TRUE(document->isDirty());
    EXPECT_EQ(QStringLiteral("R-2000"), panel.fieldText("Name")) << "the page re-reads the installed definition";
    // A field the page does not show survives the edit: the fixture's serial number is untouched.
    EXPECT_TRUE(document->device()->metadata().sn == vn::String(u8"113246"));

    // The recorded solver reaches the installed device's kinematics. The IRB chain converts to an MDH robot that
    // satisfies the analytic preconditions, so selecting the analytic solver installs it instead of falling back.
    panel.selectIkType(2);
    EXPECT_EQ(vn::robotics::kinematics::IKSolverType::Iterative, motion->metadata().ik_solver_type);
    ASSERT_NE(nullptr, motion->kinematics());
    EXPECT_EQ(vn::robotics::kinematics::IKSolverType::Iterative, motion->kinematics()->ikSolverType());
    panel.selectIkType(1);
    EXPECT_EQ(vn::robotics::kinematics::IKSolverType::Pieper, motion->metadata().ik_solver_type)
      << "the definition stores what the page states";
    ASSERT_NE(nullptr, motion->kinematics());
    EXPECT_EQ(vn::robotics::kinematics::IKSolverType::Pieper, motion->kinematics()->ikSolverType())
      << "the IRB fixture's axis/translation chain is a valid analytic robot";

    // The misc parameters are one map the page edits row by row.
    panel.addParameterRow();
    panel.setParameterCell(0, 0, QStringLiteral("vendor"));
    panel.setParameterCell(0, 1, QStringLiteral("acme"));
    ASSERT_EQ(1u, document->device()->additionalParameters().size());
    EXPECT_TRUE(document->device()->additionalParameters().at(vn::String(u8"vendor")) == vn::String(u8"acme"));
    EXPECT_EQ(1, panel.parameterCount());

    // Two rows stating one key are refused: the table goes back to what the definition holds.
    panel.addParameterRow();
    panel.setParameterCell(1, 0, QStringLiteral("vendor"));
    EXPECT_EQ(1u, document->device()->additionalParameters().size());
    EXPECT_EQ(1, panel.parameterCount()) << "a duplicate key is not stored and the table is restated";
}

TEST(RobotStudioTest, TheDeviceInformationPanelIsReadOnlyForASceneInstance)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::DeviceInfoPanel panel;
    panel.follow(documents, window);

    auto* document = openWorkcellDocument(documents, cellWithIrbRobot(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    auto* motion = firstMotionDevice(*document->workcell());
    ASSERT_NE(nullptr, motion);
    view->selectObject(motion);

    EXPECT_FALSE(panel.editable()) << "a scene instance has no definition to install";
    EXPECT_EQ(robotstudio::productText(motion->metadata().name), panel.fieldText("Name"));

    // The values are shown and cannot be written: a finished edit of a read-only field changes nothing.
    panel.putFieldText("Name", QStringLiteral("attempt"));
    panel.commitFields();
    EXPECT_TRUE(motion->metadata().name != vn::String(u8"attempt"));
    EXPECT_FALSE(document->isDirty());
}

TEST(RobotStudioTest, TheOpticsPageGivesAScannerLinkACameraRoleAndItsNumbers)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto* document = openScannerDocument(documents, vn::String(u8"eye"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));
    auto* device = document->device();
    ASSERT_NE(nullptr, device);
    ASSERT_EQ(2u, device->links().size()) << "the base link and the camera mount";

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::LinkListPanel list;
    robotstudio::LinkInfoPanel panel;
    list.follow(documents, window);
    panel.follow(documents, window);

    EXPECT_EQ(QStringLiteral("Link"), list.rowKind(1)) << "an ordinary link states what it is";
    EXPECT_TRUE(panel.opticsPageVisible()) << "a scanner definition offers the Optics page";

    // The base link is the panel's default subject, and it takes no role: it hangs on no joint a part could name.
    EXPECT_EQ(0, panel.opticsRoleIndex());
    EXPECT_FALSE(panel.opticsNumbersEnabled());
    EXPECT_EQ(3, panel.opticsRoleCount()) << "Link / Camera / Projector, one word each";

    // The mount link is an ordinary link until a role names it.
    view->selectLink(device, 1);
    EXPECT_EQ(0, panel.opticsRoleIndex());
    EXPECT_FALSE(panel.opticsNumbersEnabled());

    panel.selectOpticsRole(1);
    EXPECT_EQ(static_cast<int>(robotstudio::kit::LinkRole::Camera),
              static_cast<int>(robotstudio::kit::linkRole(*device, vn::String(u8"camera_mount"))));
    EXPECT_TRUE(document->isDirty()) << "a role is definition content";
    EXPECT_TRUE(panel.opticsNumbersEnabled());
    EXPECT_EQ(1, panel.opticsRoleIndex());
    EXPECT_EQ(QStringLiteral("Camera"), list.rowKind(1)) << "the list states the role the definition holds";

    // A finished field writes the whole pinhole spec through the document's verb.
    panel.putOpticsNumber(0, 1280.0);
    panel.putOpticsNumber(1, 1024.0);
    panel.putOpticsNumber(2, 1100.0);
    panel.putOpticsNumber(3, 1090.0);
    panel.putOpticsNumber(4, 640.0);
    panel.putOpticsNumber(5, 512.0);
    panel.putOpticsNumber(6, 300.0);
    panel.putOpticsNumber(7, 2500.0);
    const std::optional<robotstudio::kit::PinholeSpec> stored =
      robotstudio::kit::pinholeSpec(*device, vn::String(u8"camera_mount"));
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(1280, stored->width);
    EXPECT_EQ(1024, stored->height);
    EXPECT_DOUBLE_EQ(1100.0, stored->design_intrinsics.focal_x);
    EXPECT_DOUBLE_EQ(512.0, stored->design_intrinsics.center_y);
    EXPECT_DOUBLE_EQ(300.0, stored->near_plane);
    EXPECT_DOUBLE_EQ(2500.0, stored->far_plane);
    EXPECT_DOUBLE_EQ(1280.0, panel.opticsNumber(0)) << "the page restates what the definition holds";

    // A switch to the other kind keeps what the page states: correcting the role is not a reset (2.46).
    panel.selectOpticsRole(2);
    EXPECT_EQ(static_cast<int>(robotstudio::kit::LinkRole::Projector),
              static_cast<int>(robotstudio::kit::linkRole(*device, vn::String(u8"camera_mount"))));
    EXPECT_TRUE(panel.opticsNumbersEnabled());
    EXPECT_EQ(2, panel.opticsRoleIndex());
    EXPECT_DOUBLE_EQ(1280.0, panel.opticsNumber(0)) << "the numbers follow the kind";
    EXPECT_DOUBLE_EQ(300.0, panel.opticsNumber(6));
    EXPECT_EQ(QStringLiteral("Projector"), list.rowKind(1));

    // Clearing the role removes the part and locks the numbers again.
    panel.selectOpticsRole(0);
    EXPECT_EQ(static_cast<int>(robotstudio::kit::LinkRole::None),
              static_cast<int>(robotstudio::kit::linkRole(*device, vn::String(u8"camera_mount"))));
    EXPECT_FALSE(panel.opticsNumbersEnabled());
    EXPECT_EQ(QStringLiteral("Link"), list.rowKind(1));
    const auto* scanner = dynamic_cast<const vn::robotics::workcell::Scanner*>(device);
    ASSERT_NE(nullptr, scanner);
    EXPECT_TRUE(scanner->cameras().empty());
    EXPECT_TRUE(scanner->projectors().empty());
}

TEST(RobotStudioTest, TheOpticsPageIsNotOfferedForADeviceThatIsNotAScanner)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::LinkInfoPanel panel;
    panel.follow(documents, window);

    auto* document = openFixtureDevice(documents, "robotstudio-optics-device.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));
    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    EXPECT_FALSE(panel.opticsPageVisible()) << "only a scanner definition carries a camera or a projector";
}

TEST(RobotStudioTest, TheDeviceInformationPanelWritesAScannersMeasurementVolume)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::DeviceInfoPanel panel;
    panel.follow(documents, window);

    auto* document = openScannerDocument(documents, vn::String(u8"eye"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));
    auto* device = document->device();
    ASSERT_NE(nullptr, device);

    // The page exists for a scanner only, and offers "None" plus every named frame (the joint of the mount).
    EXPECT_TRUE(panel.measurementVisible());
    EXPECT_EQ(2, panel.measurementOriginCount());
    EXPECT_EQ(0, panel.measurementOriginIndex()) << "a new scanner measures nothing yet";
    EXPECT_EQ(QStringLiteral("None"), panel.measurementOriginText(0));
    EXPECT_EQ(QStringLiteral("joint_camera_mount"), panel.measurementOriginText(1));

    panel.selectMeasurementOrigin(1);
    panel.setMeasurementNumber(0, 0, 100.0);
    panel.setMeasurementNumber(0, 1, 80.0);
    panel.setMeasurementNumber(0, 2, 300.0);
    panel.setMeasurementNumber(1, 0, 200.0);
    panel.setMeasurementNumber(1, 1, 160.0);
    panel.setMeasurementNumber(1, 2, 800.0);
    panel.setMeasurementNumber(2, 0, 400.0);
    panel.setMeasurementNumber(2, 1, 320.0);
    panel.setMeasurementNumber(2, 2, 2500.0);

    const auto& stored = robotstudio::kit::measurementParameters(*device);
    EXPECT_TRUE(stored.origin_frame_name == vn::String(u8"joint_camera_mount"));
    EXPECT_DOUBLE_EQ(100.0, stored.near_plane.width);
    EXPECT_DOUBLE_EQ(800.0, stored.best_plane.distance);
    EXPECT_DOUBLE_EQ(2500.0, stored.far_plane.distance);
    EXPECT_TRUE(document->isDirty());
    EXPECT_DOUBLE_EQ(2500.0, panel.measurementNumber(2, 2)) << "the page restates the stored volume";

    // A method that is not a scanner has no measurement to state, and the page says so by not offering the tab.
    auto* robot = openFixtureDevice(documents, "robotstudio-measure-device.rsdev");
    ASSERT_NE(nullptr, robot);
    ASSERT_TRUE(documents.setCurrent(robot));
    EXPECT_FALSE(panel.measurementVisible()) << "only a scanner stores a measurement volume";
}

TEST(RobotStudioTest, ThePosePanelPlacesTheSelectedObjectInAReferenceFrame)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::SceneObjectPosePanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(QStringLiteral("— (no current document)"), panel.subjectText());
    EXPECT_FALSE(panel.placementEditable());

    auto* document = openWorkcellDocument(documents, cellWithMountedPart(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    EXPECT_EQ(QStringLiteral("No object selected"), panel.subjectText());
    EXPECT_EQ(3, panel.referenceFrameCount()) << "the world frame and the two objects";
    EXPECT_EQ(QStringLiteral("World"), panel.referenceFrameText(0));

    auto* table = document->workcell()->findObject(vn::String(u8"table"));
    auto* part  = document->workcell()->findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, table);
    ASSERT_NE(nullptr, part);

    // The table placed in the world: one content change, and its subtree follows.
    view->selectObject(table);
    EXPECT_EQ(QStringLiteral("table"), panel.subjectText());
    EXPECT_TRUE(panel.placementEditable());
    ASSERT_FALSE(document->isDirty());
    panel.setReferenceFrameIndex(0);
    panel.setPlacement(vn::math::Vec3d(100.0, 0.0, 0.0), vn::math::Vec3d(0.0, 0.0, 90.0));
    EXPECT_TRUE(document->isDirty());
    EXPECT_NEAR(100.0, vn::robotics::kinematics::Frame::frameInWorld(table->baseFrame(), document->state()).translation.x, 1.0e-9);
    EXPECT_NEAR(100.0, vn::robotics::kinematics::Frame::frameInWorld(part->baseFrame(), document->state()).translation.x, 1.0e-9)
      << "a placement takes the object's subtree with it";

    // The selected part states its pose in the table's frame, so its numbers are not the world pose's.
    view->selectObject(part);
    EXPECT_EQ(QStringLiteral("part"), panel.subjectText());
    int table_index = -1;
    for (int index = 0; index < panel.referenceFrameCount(); ++index) {
        if (panel.referenceFrameText(index) == QStringLiteral("table")) {
            table_index = index;
            break;
        }
    }
    ASSERT_GE(table_index, 0);
    panel.setReferenceFrameIndex(table_index);
    EXPECT_NEAR(0.0, panel.placementOffset().x, 1.0e-9) << "the part sits at the table's origin";

    // One finished field is one content edit; the kit composes the stated pose through the reference into the parent.
    panel.setPlacement(vn::math::Vec3d(10.0, 20.0, 0.0), vn::math::Vec3d());
    EXPECT_EQ(table_index, panel.referenceFrameIndex()) << "the content change refilled the list and kept the frame";
    EXPECT_NEAR(10.0, part->baseFrame()->fixedTransform().translation.x, 1.0e-9);
    const vn::math::Isometry3d part_world = vn::robotics::kinematics::Frame::frameInWorld(part->baseFrame(), document->state());
    EXPECT_NEAR(80.0, part_world.translation.x, 1.0e-9) << "the table is at 100 mm and turned 90 degrees about Z";
    EXPECT_NEAR(10.0, part_world.translation.y, 1.0e-9);

    // Picking another reference restates the numbers and writes nothing.
    const vn::math::Isometry3d stored = part->baseFrame()->fixedTransform();
    panel.setReferenceFrameIndex(0);
    EXPECT_TRUE(stored.translation.isEqual(part->baseFrame()->fixedTransform().translation, 1.0e-12))
      << "a reference pick is a display choice, not an edit";
    EXPECT_NEAR(80.0, panel.placementOffset().x, 1.0e-9) << "the same pose restated in the world frame";
    EXPECT_NEAR(10.0, panel.placementOffset().y, 1.0e-9);

    // Reset returns the object to the pose it had when it was selected - the table's origin.
    panel.resetPlacement();
    EXPECT_NEAR(0.0, part->baseFrame()->fixedTransform().translation.x, 1.0e-9);

    // Ok records the current pose as the new baseline, so Reset returns to that pose instead.
    panel.setPlacement(vn::math::Vec3d(5.0, 0.0, 0.0), vn::math::Vec3d());
    EXPECT_NEAR(5.0, vn::robotics::kinematics::Frame::frameInWorld(part->baseFrame(), document->state()).translation.x, 1.0e-9);
    panel.acceptPlacement();
    panel.setPlacement(vn::math::Vec3d(50.0, 0.0, 0.0), vn::math::Vec3d());
    EXPECT_NEAR(50.0, vn::robotics::kinematics::Frame::frameInWorld(part->baseFrame(), document->state()).translation.x, 1.0e-9);
    panel.resetPlacement();
    EXPECT_NEAR(5.0, vn::robotics::kinematics::Frame::frameInWorld(part->baseFrame(), document->state()).translation.x, 1.0e-9);
}

TEST(RobotStudioTest, ThePosePanelStatesWhyADeviceDocumentHasNoPose)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::SceneObjectPosePanel panel;
    panel.follow(documents, window);

    auto* document = openFixtureDevice(documents, "robotstudio-pose-device.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    // A definition holds no scene object, so the panel says so instead of offering fields that could not write.
    EXPECT_EQ(QStringLiteral("A pose belongs to a scene object, and a device definition holds none"), panel.subjectText());
    EXPECT_FALSE(panel.placementEditable());
    EXPECT_EQ(0, panel.referenceFrameCount());
}

TEST(RobotStudioTest, CreatingADeviceStatesItsKind)
{
    // A document belongs to the application's manager (the command creates into it), so this case uses that one and
    // leaves it empty: the type registration is idempotent, the documents are not.
    auto* documents = vn::appfw::Application::current()->documentManager();
    ASSERT_NE(nullptr, documents);
    for (vn::appfw::Document* open : documents->documents()) {
        ASSERT_TRUE(documents->close(open).isClosed());
    }
    ASSERT_TRUE(registerRobotTypes(*documents));

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerCreationCommands(*commands);

    vn::appfw::CommandTarget target; // creating needs no document and no view: it makes one
    const auto created = commands->executeCommandAndWait(
      vn::String(u8"create_device"),
      vn::appfw::CommandArguments::fromValues(
        { { vn::String(u8"kind"), vn::appfw::CommandValue(vn::String(u8"positioner")) } }),
      target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, created.status()) << created.message().as_std_str();

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents->current());
    ASSERT_NE(nullptr, document) << "creating selects the document it made";
    EXPECT_EQ(1u, documents->documents().size());
    EXPECT_EQ(QStringLiteral("Untitled positioner"), robotstudio::productText(document->title()));
    EXPECT_FALSE(document->source().valid()) << "a new document has no source to save back to";
    EXPECT_FALSE(document->isDirty());

    const auto* device = document->device();
    ASSERT_NE(nullptr, device);
    EXPECT_EQ(vn::robotics::workcell::DeviceKind::Positioner, device->deviceKind())
      << "the kind is what the definition IS, not a later edit";
    ASSERT_EQ(1u, device->links().size());
    EXPECT_EQ(QStringLiteral("base"), robotstudio::productText(device->links().front()->name()));
    EXPECT_TRUE(device->joints().empty());

    // A kind the product cannot build is not a choice: the declared set refuses it before the command runs.
    const auto refused = commands->executeCommandAndWait(
      vn::String(u8"create_device"),
      vn::appfw::CommandArguments::fromValues(
        { { vn::String(u8"kind"), vn::appfw::CommandValue(vn::String(u8"tool")) } }),
      target);
    EXPECT_EQ(vn::appfw::CommandStatus::InvalidArguments, refused.status());
    EXPECT_EQ(1u, documents->documents().size()) << "a refused choice creates nothing";
}

TEST(RobotStudioTest, CreatingASceneStartsAnEmptyWorkcell)
{
    auto* documents = vn::appfw::Application::current()->documentManager();
    ASSERT_NE(nullptr, documents);
    for (vn::appfw::Document* open : documents->documents()) {
        ASSERT_TRUE(documents->close(open).isClosed());
    }
    ASSERT_TRUE(registerRobotTypes(*documents));

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerCreationCommands(*commands);

    vn::appfw::CommandTarget target;
    const auto created = commands->executeCommandAndWait(vn::String(u8"create_scene"), {}, target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, created.status()) << created.message().as_std_str();

    auto* document = dynamic_cast<robotstudio::WorkcellDocument*>(documents->current());
    ASSERT_NE(nullptr, document) << "a scene is the other document type, and it is selected";
    ASSERT_NE(nullptr, document->workcell());
    EXPECT_TRUE(document->workcell()->objects().empty()) << "a new scene starts empty and grows through its edits";
    EXPECT_EQ(QStringLiteral("Untitled scene"), robotstudio::productText(document->title()));
    EXPECT_FALSE(document->source().valid());
    EXPECT_FALSE(document->isDirty());
}

TEST(RobotStudioTest, ADocumentSavesAsAPackageAndKeepsThatFileAsItsSource)
{
    auto* documents = vn::appfw::Application::current()->documentManager();
    ASSERT_NE(nullptr, documents);
    for (vn::appfw::Document* open : documents->documents()) {
        ASSERT_TRUE(documents->close(open).isClosed());
    }
    ASSERT_TRUE(registerRobotTypes(*documents));

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerCreationCommands(*commands);

    vn::appfw::CommandTarget target;
    const auto created = commands->executeCommandAndWait(
      vn::String(u8"create_device"),
      vn::appfw::CommandArguments::fromValues(
        { { vn::String(u8"kind"), vn::appfw::CommandValue(vn::String(u8"manipulator")) } }),
      target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, created.status()) << created.message().as_std_str();

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents->current());
    ASSERT_NE(nullptr, document);
    ASSERT_FALSE(document->source().valid()) << "a new document has nowhere to be written back to";

    // The type states its own package - the only writable format, whose suffix hints derive the save facts.
    const std::optional<vn::appfw::DocumentTypeInfo> info = documents->typeInfo(kDeviceType);
    ASSERT_TRUE(info.has_value());
    ASSERT_EQ(1u, info->save_extensions.size());
    EXPECT_TRUE(vn::String(u8"rsdev") == info->save_extensions.front()) << "a device is saved as its .rsdev package";

    const std::filesystem::path loose = std::filesystem::temp_directory_path() / "robotstudio-loose-save.vdev";
    std::filesystem::remove(loose);
    EXPECT_FALSE(documents->saveAs(*document, vn::appfw::fileSource(loose), u8"rsdev"))
      << "the writer refuses a loose .vdev path";
    EXPECT_FALSE(document->source().valid()) << "a refused save-as records nothing";
    EXPECT_FALSE(std::filesystem::exists(loose));

    // A save-as to a package writes it, records it as the source, and leaves the document clean; save() then writes
    // back to that same file.
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-saved-as.rsdev";
    std::filesystem::remove(package);
    document->commitChange();
    EXPECT_TRUE(document->isDirty());
    ASSERT_TRUE(documents->saveAs(*document, vn::appfw::fileSource(package), u8"rsdev"));
    EXPECT_TRUE(std::filesystem::exists(package));
    EXPECT_TRUE(document->source() == vn::appfw::fileSource(package));
    EXPECT_EQ(document->format(), vn::String(u8"rsdev"));
    EXPECT_FALSE(document->isDirty());

    document->commitChange();
    EXPECT_TRUE(documents->canSave(*document));
    EXPECT_TRUE(documents->save(*document));
    EXPECT_FALSE(document->isDirty()) << "save() writes back through the source the save-as recorded";
    std::filesystem::remove(package);
}

namespace
{

/**
 * @brief Installs the product's close question for the length of one case and removes it again.
 *
 * @details
 * - A case installs it on its OWN manager, so nothing here reaches the suite's shared application; the guard still
 *   removes the callback before the closure that names itself dies, which is what keeps the two lifetimes in order.
 */
class InstalledCloseQuestion {
  public:
    InstalledCloseQuestion(vn::appfw::DocumentManager& documents, robotstudio::CloseQuestion question)
      : documents_(documents)
      , question_(std::move(question))
    {
        documents_.setCloseQuestion([this](vn::appfw::Document& asked) { return question_.resolve(asked); });
    }

    ~InstalledCloseQuestion()
    {
        documents_.setCloseQuestion({});
    }

    InstalledCloseQuestion(const InstalledCloseQuestion&)            = delete;
    InstalledCloseQuestion& operator=(const InstalledCloseQuestion&) = delete;

  private:
    vn::appfw::DocumentManager& documents_;
    robotstudio::CloseQuestion  question_;
};

} // namespace

TEST(RobotStudioTest, ACancelledCloseQuestionLeavesTheDirtyDocumentOpen)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerRobotTypes(documents));

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, document);
    document->commitChange();
    ASSERT_TRUE(document->isDirty());

    int writes = 0;
    const InstalledCloseQuestion question{
      documents, robotstudio::CloseQuestion{
                   [](const vn::appfw::Document&) { return robotstudio::KeepChangesAnswer::Cancel; },
                   [&writes](vn::appfw::Document&) {
                       ++writes;
                       return vn::appfw::CloseAnswer::allow();
                   }}};

    // The refusal that reached the question is the document's own (it is dirty), so the answer decides, and a cancel
    // is the party that asked for the close saying no - nothing is written and nothing is explained back.
    const vn::appfw::CloseResult outcome = documents.close(document);
    EXPECT_FALSE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::Question);
    EXPECT_TRUE(outcome.reason().empty());
    EXPECT_EQ(writes, 0);
    EXPECT_EQ(1u, documents.documents().size()) << "a refusal changes nothing";
    EXPECT_TRUE(document->isDirty()) << "the content is still unsaved";
}

TEST(RobotStudioTest, ADiscardedCloseQuestionLetsTheDirtyDocumentCloseWithoutWriting)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerRobotTypes(documents));

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, document);
    document->commitChange();

    int writes = 0;
    const InstalledCloseQuestion question{
      documents, robotstudio::CloseQuestion{
                   [](const vn::appfw::Document&) { return robotstudio::KeepChangesAnswer::Discard; },
                   [&writes](vn::appfw::Document&) {
                       ++writes;
                       return vn::appfw::CloseAnswer::allow();
                   }}};

    EXPECT_TRUE(documents.close(document).isClosed());
    EXPECT_EQ(writes, 0) << "the user answered the very question canClose() raised: nothing has to be written";
    EXPECT_TRUE(documents.documents().empty());
}

TEST(RobotStudioTest, TheSaveAnswerIsTheWritesOwnOutcome)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));

    // A document with a source: the write half is the manager's save verb through the type's rsdev format, and a
    // successful write is what lets the close happen - which is the whole point of asking before the content goes.
    auto* saved = openFixtureDevice(documents, "robotstudio-close-save.rsdev");
    ASSERT_NE(nullptr, saved);
    saved->commitChange();
    ASSERT_TRUE(saved->isDirty());

    {
        const InstalledCloseQuestion question{
          documents, robotstudio::CloseQuestion{
                       [](const vn::appfw::Document&) { return robotstudio::KeepChangesAnswer::Save; },
                       [&documents](vn::appfw::Document& document) {
                           return documents.save(document)
                                    ? vn::appfw::CloseAnswer::allow()
                                    : vn::appfw::CloseAnswer::refuse(vn::String(u8"could not be written"));
                       }}};
        EXPECT_TRUE(documents.close(saved).isClosed()) << "the answered save settled the refusal the document raised";
    }
    EXPECT_TRUE(documents.documents().empty());

    // A write that fails is the answer's own outcome: the document stays open with its content, its dirty flag, and the
    // sentence the question stated - presented by the framework like a gate's, not by a second dialog of the product.
    auto* unsaved = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, unsaved);
    unsaved->commitChange();
    {
        const InstalledCloseQuestion failing{
          documents, robotstudio::CloseQuestion{
                       [](const vn::appfw::Document&) { return robotstudio::KeepChangesAnswer::Save; },
                       [](vn::appfw::Document&) { return vn::appfw::CloseAnswer::refuse(vn::String(u8"could not be written")); }}};
        const vn::appfw::CloseResult outcome = documents.close(unsaved);
        EXPECT_FALSE(outcome.isClosed()) << "a save that did not happen must not let the content go";
        EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::Question);
        EXPECT_EQ(outcome.reason(), vn::String(u8"could not be written")) << "the question's sentence travels with the outcome";
        EXPECT_TRUE(unsaved->isDirty());
    }
}

namespace
{

/**
 * @brief Asks the quit question from inside a running command, so the chain acting on the document is what it sees.
 */
class QuitProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static bool      s_allowed = true;
    inline static bool      s_asked   = false;
    inline static vn::String s_reason;

    vn::String name() const override
    {
        return vn::String(u8"robotstudio_quit_probe");
    }

    vn::String group() const override
    {
        return vn::String(u8"Test");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.needs_document = true;
        return declared;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        auto* app       = context != nullptr ? context->application() : nullptr;
        auto* documents = app != nullptr ? app->documentManager() : nullptr;
        auto* commands  = app != nullptr ? app->commandManager() : nullptr;
        if (documents != nullptr && commands != nullptr) {
            // A question that records instead of showing a box: a case must never block on a modal.
            const robotstudio::CloseQuestion question{
              [](const vn::appfw::Document&) {
                  s_asked = true;
                  return robotstudio::KeepChangesAnswer::Discard;
              },
              [](vn::appfw::Document&) { return vn::appfw::CloseAnswer::allow(); }};
            const vn::appfw::CloseAnswer answer = robotstudio::askToQuit(*documents, *commands, question);
            s_allowed                               = answer.allowed;
            s_reason                                = answer.reason;
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(QuitProbeCommand, vn::appfw::Command)

} // namespace

TEST(RobotStudioTest, AQuitAsksEveryDocumentThatCannotCloseSilently)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerRobotTypes(documents));
    vn::appfw::CommandManager commands(vn::appfw::Application::current());

    auto* first = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, first);
    first->commitChange();
    auto* second = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, second);
    second->commitChange();
    auto* clean = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, clean) << "a document that may close silently is never asked about";

    int asked = 0;
    const robotstudio::CloseQuestion question{
      [&asked](const vn::appfw::Document&) {
          ++asked;
          return robotstudio::KeepChangesAnswer::Discard;
      },
      [](vn::appfw::Document&) { return vn::appfw::CloseAnswer::allow(); }};

    const vn::appfw::CloseAnswer answer = robotstudio::askToQuit(documents, commands, question);
    EXPECT_TRUE(answer.allowed);
    EXPECT_TRUE(answer.reason.empty()) << "an allowed close has nothing to present";
    EXPECT_EQ(asked, 2) << "one question per unsaved document, and none for the clean one";
}

TEST(RobotStudioTest, ACancelledQuitQuestionKeepsTheApplicationOpen)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerRobotTypes(documents));
    vn::appfw::CommandManager commands(vn::appfw::Application::current());

    auto* first = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, first);
    first->commitChange();
    auto* second = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, second);
    second->commitChange();

    int asked = 0;
    const robotstudio::CloseQuestion question{
      [&asked](const vn::appfw::Document&) {
          ++asked;
          return robotstudio::KeepChangesAnswer::Cancel;
      },
      [](vn::appfw::Document&) { return vn::appfw::CloseAnswer::allow(); }};

    const vn::appfw::CloseAnswer answer = robotstudio::askToQuit(documents, commands, question);
    EXPECT_FALSE(answer.allowed) << "the application stays open";
    EXPECT_TRUE(answer.reason.empty()) << "the user cancelled: nothing has to be explained back to them";
    EXPECT_EQ(asked, 1) << "the first cancel stops the walk, so the second document is not asked";
    EXPECT_EQ(2u, documents.documents().size()) << "and nothing was written or closed";
}

TEST(RobotStudioTest, AQuitAsksAboutADocumentCreatedWhileAQuestionWasOpen)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerRobotTypes(documents));
    vn::appfw::CommandManager commands(vn::appfw::Application::current());

    auto* first = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, first);
    first->commitChange();

    int asked = 0;
    const robotstudio::CloseQuestion question{
      // The question stands for the modal it runs: while it is open the event loop is live, so a command can open
      // another document and edit it. A quit that read the open set once would discard that one without asking.
      [&documents, &asked](const vn::appfw::Document&) {
          ++asked;
          if (asked == 1) {
              auto* second = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
              EXPECT_NE(nullptr, second);
              second->commitChange();
          }
          return robotstudio::KeepChangesAnswer::Discard;
      },
      [](vn::appfw::Document&) { return vn::appfw::CloseAnswer::allow(); }};

    const vn::appfw::CloseAnswer answer = robotstudio::askToQuit(documents, commands, question);
    EXPECT_TRUE(answer.allowed);
    EXPECT_EQ(asked, 2) << "the document created while the first question was open is asked before the quit";
}

TEST(RobotStudioTest, AQuitRefusesWhileACommandActsOnADocument)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(nullptr, app);
    auto* documents = app->documentManager();
    auto* commands  = app->commandManager();
    ASSERT_NE(nullptr, documents);
    ASSERT_NE(nullptr, commands);

    // A question that lets a close happen, so this case's cleanup cannot block on a dialog.
    const InstalledCloseQuestion cleanup{
      *documents, robotstudio::CloseQuestion{
                    [](const vn::appfw::Document&) { return robotstudio::KeepChangesAnswer::Discard; },
                    [](vn::appfw::Document&) { return vn::appfw::CloseAnswer::allow(); }}};

    for (vn::appfw::Document* open : documents->documents()) {
        ASSERT_TRUE(documents->close(open).isClosed());
    }
    ASSERT_TRUE(registerRobotTypes(*documents));

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents->create(kDeviceType));
    ASSERT_NE(nullptr, document);
    document->commitChange();

    ASSERT_TRUE(commands->registerCommand<QuitProbeCommand>(vn::String(u8"robotstudio_quit_probe")));
    QuitProbeCommand::s_allowed = true;
    QuitProbeCommand::s_asked   = false;
    QuitProbeCommand::s_reason.clear();

    vn::appfw::CommandTarget target;
    target.document = document;
    ASSERT_EQ(vn::appfw::CommandStatus::Success,
              commands->executeCommandAndWait(vn::String(u8"robotstudio_quit_probe"), target).status());

    // The chain that asked declared this document, so the quit is refused BEFORE the user is asked about content: a
    // save offered now would promise content the command may still change.
    EXPECT_FALSE(QuitProbeCommand::s_allowed);
    EXPECT_FALSE(QuitProbeCommand::s_asked) << "work still acting on a document is answered before the content question";
    EXPECT_NE(vn::String::npos, QuitProbeCommand::s_reason.find(u8"robotstudio_quit_probe"))
      << "the refusal names the work, so the user knows what to wait for";

    // The case's own question lets it clean up; this manager is the suite's, so a dirty document left open would make
    // every later case refuse its own cleanup.
    ASSERT_TRUE(documents->close(document).isClosed());
}

TEST(RobotStudioTest, OpeningADeviceThroughTheCommandReadsTheFileAndSelectsIt)
{
    auto* documents = vn::appfw::Application::current()->documentManager();
    ASSERT_NE(nullptr, documents);
    for (vn::appfw::Document* open : documents->documents()) {
        ASSERT_TRUE(documents->close(open).isClosed());
    }
    ASSERT_TRUE(registerRobotTypes(*documents));
    ASSERT_TRUE(registerDocumentOpeners(*documents));

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    (void)commands->unregisterCommand(vn::String(u8"open_document"));
    (void)commands->registerCommand<vn::app_shell::OpenDocumentCommand>(vn::String(u8"open_document"));

    const std::filesystem::path asset   = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-open-device.rsdev";
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    vn::appfw::CommandTarget target;
    // The read hops to a worker, so the task is driven by the dispatcher's pump (a plain `.result()` would deadlock).
    const auto opened = vn::appfw::MainThreadDispatcher::runToCompletion(commands->executeCommandAsync(
      vn::String(u8"open_document"),
      vn::appfw::CommandArguments::fromValues(
        { { vn::String(u8"type"), vn::appfw::CommandValue(vn::String(u8"device")) },
          { vn::String(u8"input"), vn::appfw::CommandValue(vn::appfw::sourceText(vn::appfw::fileSource(package))) } }),
      target));
    ASSERT_EQ(vn::appfw::CommandStatus::Success, opened.status()) << opened.message().as_std_str();

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents->current());
    ASSERT_NE(nullptr, document) << "the opened device is the current document";
    ASSERT_NE(nullptr, document->device());
    EXPECT_TRUE(document->source() == vn::appfw::fileSource(package))
      << "the document saves back to the file it was opened from";
    EXPECT_EQ(QStringLiteral("robotstudio-open-device.rsdev"), robotstudio::productText(document->title()));
    EXPECT_FALSE(document->isDirty());

    std::filesystem::remove(package);
}

TEST(RobotStudioTest, OpeningASceneThroughTheCommandReadsTheFileAndSelectsIt)
{
    auto* documents = vn::appfw::Application::current()->documentManager();
    ASSERT_NE(nullptr, documents);
    for (vn::appfw::Document* open : documents->documents()) {
        ASSERT_TRUE(documents->close(open).isClosed());
    }
    ASSERT_TRUE(registerRobotTypes(*documents));
    ASSERT_TRUE(registerDocumentOpeners(*documents));

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    (void)commands->unregisterCommand(vn::String(u8"open_document"));
    (void)commands->registerCommand<vn::app_shell::OpenDocumentCommand>(vn::String(u8"open_document"));

    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-open-scene.rscell";
    const auto                  saved   = robotstudio::kit::saveWorkcellFile(*cellWithOnePart(u8"part"), package);
    ASSERT_TRUE(saved.ok) << saved.reason.as_std_str();

    vn::appfw::CommandTarget target;
    const auto opened = vn::appfw::MainThreadDispatcher::runToCompletion(commands->executeCommandAsync(
      vn::String(u8"open_document"),
      vn::appfw::CommandArguments::fromValues(
        { { vn::String(u8"type"), vn::appfw::CommandValue(vn::String(u8"scene")) },
          { vn::String(u8"input"), vn::appfw::CommandValue(vn::appfw::sourceText(vn::appfw::fileSource(package))) } }),
      target));
    ASSERT_EQ(vn::appfw::CommandStatus::Success, opened.status()) << opened.message().as_std_str();

    auto* document = dynamic_cast<robotstudio::WorkcellDocument*>(documents->current());
    ASSERT_NE(nullptr, document) << "the opened workcell is the current document";
    ASSERT_NE(nullptr, document->workcell());
    EXPECT_EQ(1u, document->workcell()->objects().size());
    EXPECT_TRUE(document->source() == vn::appfw::fileSource(package));
    EXPECT_FALSE(document->isDirty());

    std::filesystem::remove(package);
}

TEST(RobotStudioTest, ReloadingADocumentAdoptsItsSourceForBothTypes)
{
    auto* documents = vn::appfw::Application::current()->documentManager();
    ASSERT_NE(nullptr, documents);
    for (vn::appfw::Document* open : documents->documents()) {
        ASSERT_TRUE(documents->close(open).isClosed());
    }
    ASSERT_TRUE(registerRobotTypes(*documents));
    ASSERT_TRUE(registerDocumentOpeners(*documents));

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    (void)commands->registerCommand<robotstudio::ReloadRoboticsDocumentCommand>(vn::String(u8"reload_document"));

    vn::appfw::CommandTarget target;

    // A DEVICE: a library entry added in memory is not in the file, so the device's own read must drop it.
    auto* device_document = openFixtureDevice(*documents, "robotstudio-reload.rsdev");
    ASSERT_NE(nullptr, device_document);
    ASSERT_TRUE(documents->setCurrent(device_document));

    auto material =
      robotstudio::kit::addMaterial(*device_document->device(), robotstudio::kit::MaterialSpec{ .name = vn::String(u8"bracket paint") });
    ASSERT_NE(nullptr, material.definition);
    const std::size_t materials_in_file = device_document->device()->materials().size();
    const auto        installed         = device_document->installDefinition(std::move(material.definition));
    ASSERT_TRUE(installed.ok) << installed.reason.as_std_str();
    EXPECT_TRUE(device_document->isDirty());
    EXPECT_EQ(materials_in_file + 1, device_document->device()->materials().size());

    target.document = device_document;
    const auto reloaded_device = commands->executeCommandAndWait(vn::String(u8"reload_document"), {}, target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, reloaded_device.status()) << reloaded_device.message().as_std_str();
    EXPECT_TRUE(documents->current() == device_document) << "a reload replaces the content, not the document";
    EXPECT_FALSE(device_document->isDirty());
    EXPECT_EQ(materials_in_file, device_document->device()->materials().size()) << "the file, not the unsaved edit, is adopted";

    // A SCENE: the same command answers its own format, so an object added in memory disappears too.
    const std::filesystem::path scene_package = std::filesystem::temp_directory_path() / "robotstudio-reload.rscell";
    const auto                  scene_saved   = robotstudio::kit::saveWorkcellFile(*cellWithOnePart(u8"part"), scene_package);
    ASSERT_TRUE(scene_saved.ok) << scene_saved.reason.as_std_str();

    robotstudio::kit::WorkcellReadResult scene_read = robotstudio::kit::readWorkcellFile(scene_package);
    ASSERT_NE(nullptr, scene_read.workcell) << scene_read.reason.as_std_str();

    robotstudio::LoadedWorkcellPayload payload;
    payload.display_name = vn::String(u8"cell");
    payload.source       = vn::appfw::fileSource(scene_package);
    payload.workcell     = std::shared_ptr<vn::robotics::workcell::Workcell>(std::move(scene_read.workcell));
    auto* scene_document = dynamic_cast<robotstudio::WorkcellDocument*>(documents->open(&payload));
    ASSERT_NE(nullptr, scene_document);
    ASSERT_TRUE(documents->setCurrent(scene_document));

    auto extra = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"extra"));
    vn::robotics::workcell::Visual extra_visual;
    extra_visual.setShape(vn::make_shared<vn::models::Box>(0.25f, 0.25f, 0.25f));
    extra->visuals().push_back(extra_visual);
    const auto added = scene_document->applyStructureEdit(
      [&](vn::robotics::workcell::Workcell& cell) { return robotstudio::kit::addRigidObject(cell, std::move(extra)); });
    ASSERT_TRUE(added.ok && added.changed) << added.reason.as_std_str();
    ASSERT_EQ(2u, scene_document->workcell()->objects().size());
    EXPECT_TRUE(scene_document->isDirty());

    target.document = scene_document;
    const auto reloaded_scene = commands->executeCommandAndWait(vn::String(u8"reload_document"), {}, target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, reloaded_scene.status()) << reloaded_scene.message().as_std_str();
    EXPECT_TRUE(documents->current() == scene_document);
    EXPECT_FALSE(scene_document->isDirty());
    EXPECT_EQ(1u, scene_document->workcell()->objects().size()) << "the file, not the unsaved object, is adopted";
    EXPECT_EQ(nullptr, scene_document->workcell()->findObject(vn::String(u8"extra")));

    std::filesystem::remove(scene_package);
}

TEST(RobotStudioTest, ReloadingADocumentWithoutASourceIsNotApplicable)
{
    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    (void)commands->registerCommand<robotstudio::ReloadRoboticsDocumentCommand>(vn::String(u8"reload_document"));

    robotstudio::WorkcellDocument document(vn::String(u8"untitled"), {}, nullptr);
    vn::appfw::CommandTarget target;
    target.document = &document;
    const auto reloaded = commands->executeCommandAndWait(vn::String(u8"reload_document"), {}, target);
    EXPECT_EQ(vn::appfw::CommandStatus::NotApplicable, reloaded.status()) << "a document with no source has nothing to read";
    EXPECT_FALSE(document.isDirty());

    target.document = nullptr;
    const auto none = commands->executeCommandAndWait(vn::String(u8"reload_document"), {}, target);
    EXPECT_EQ(vn::appfw::CommandStatus::NotApplicable, none.status());

    OtherDocument other;
    target.document = &other;
    const auto foreign = commands->executeCommandAndWait(vn::String(u8"reload_document"), {}, target);
    EXPECT_EQ(vn::appfw::CommandStatus::NotApplicable, foreign.status())
      << "the command is about the robot document family, not any document";
}

TEST(RobotStudioTest, EveryDeviceKindHasAWordAndOnlyBuildableKindsAreOffered)
{
    const std::span<const robotstudio::kit::DeviceKindInfo> kinds = robotstudio::kit::deviceKinds();
    ASSERT_FALSE(kinds.empty());
    for (const robotstudio::kit::DeviceKindInfo& row : kinds) {
        EXPECT_FALSE(robotstudio::deviceKindText(row.kind).isEmpty())
          << "the New page has no word for " << row.id.as_std_str();
        EXPECT_FALSE(robotstudio::detail::deviceUntitledName(row.id).empty())
          << "a new document of this kind has no starting title";
    }

    // The kit carries no UI text, so the word switch is the other half of a catalogue row. What is OFFERED is the
    // catalogue itself: a kind it does not carry has no entry, whatever the word for it would be.
    EXPECT_EQ(nullptr, robotstudio::kit::findDeviceKind(vn::String(u8"tool")))
      << "a kind the product cannot build is not offered";
}

TEST(RobotStudioTest, AStandaloneDeviceIsPosedAsViewStateWithoutDirtyingIt)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    const std::filesystem::path asset = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-joint-device.rsdev";
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    auto read = robotstudio::kit::readDeviceFile(package);
    ASSERT_NE(nullptr, read.device.get()) << read.reason.as_std_str();

    robotstudio::LoadedDevicePayload payload;
    payload.display_name = vn::String(u8"robot");
    payload.device       = std::shared_ptr<vn::robotics::workcell::Device>(std::move(read.device));
    auto* document       = dynamic_cast<robotstudio::DeviceDocument*>(documents.open(&payload));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(document->device());
    ASSERT_NE(nullptr, motion);
    const std::size_t dof = motion->lowerBounds().size();
    ASSERT_GT(dof, 0u);

    // A device document has no teaching surface (3.8); the write is stated here as the document family's contract:
    // `.rsdev` stores the definition and no joint values, so a pose is view state and the document stays clean.
    vn::robotics::kinematics::Q q = motion->lowerBounds();
    for (std::size_t joint = 0; joint < q.size(); ++joint) {
        q[joint] = motion->lowerBounds()[joint] + 0.37 * (motion->upperBounds()[joint] - motion->lowerBounds()[joint]);
    }
    const auto posed_result = document->applyJointValues(*motion, q, robotstudio::JointWrite::Commit);
    ASSERT_TRUE(posed_result.ok) << posed_result.reason.as_std_str();
    ASSERT_TRUE(posed_result.changed);

    const vn::robotics::kinematics::Q posed = motion->getQ(document->state());
    ASSERT_EQ(dof, posed.size());
    EXPECT_NE(0.0, posed[0]) << "the bounds are +-2*pi, so a real move cannot land on the current value";
    EXPECT_FALSE(document->isDirty()) << "`.rsdev` stores the definition: a pose is view state (2.7)";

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
        for (const vn::rptr<vn::robotics::workcell::Link> candidate : motion->links()) {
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

TEST(RobotStudioTest, TheTeachingPanelTeachesOnlyAScene)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto* document = openFixtureDevice(documents, "robotstudio-teaching-device.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);

    EXPECT_EQ(0, panel.deviceCount()) << "a device definition stores no joint values, so building one never jogs it";
    EXPECT_EQ(0, panel.sliderCount());
    EXPECT_FALSE(panel.controlsSeparated()) << "a document with no rows shows no rule above them";
    EXPECT_EQ(QStringLiteral("Teaching poses a scene, and a device definition stores no joint values"), panel.messageText());
}

TEST(RobotStudioTest, TheTeachingPanelDirtiesASceneBecauseItsPackageStoresThePose)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    const std::filesystem::path asset = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-joint-scene.rsdev";
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    auto read = robotstudio::kit::readDeviceFile(package);
    ASSERT_NE(nullptr, read.device.get()) << read.reason.as_std_str();

    auto cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));
    auto* device = cell->addObject(std::move(read.device));
    ASSERT_NE(nullptr, device);

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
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

TEST(RobotStudioTest, ANewDeviceStartsWithOneBaseLinkAndTheLinkPanelsFollowIt)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::LinkListPanel list;
    robotstudio::LinkInfoPanel info;
    list.follow(documents, window);
    info.follow(documents, window);
    EXPECT_EQ(0, list.rowCount()) << "no current document, no chain";
    EXPECT_EQ(QStringLiteral("— (no current document)"), info.emptyText());

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, document) << "the device type's create factory builds a new definition";
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    ASSERT_EQ(1, list.rowCount());
    EXPECT_EQ(QStringLiteral("base"), list.rowText(0));
    EXPECT_EQ(QStringLiteral("Link"), list.rowKind(0));
    EXPECT_EQ(0, list.selectedRow()) << "a definition names its base link while nothing is picked";
    EXPECT_EQ(QStringLiteral("base"), info.nameField());
    EXPECT_EQ(robotstudio::productText(document->title()), info.valueText("Device"));
    EXPECT_FALSE(info.fieldVisible("Parent joint")) << "the base link hangs on no joint";
    EXPECT_EQ(QStringLiteral("Yes"), info.valueText("Virtual"));
    EXPECT_EQ(QStringLiteral("0"), info.valueText("Visuals"));
    EXPECT_EQ(QStringLiteral("0"), info.valueText("Collisions"));
    EXPECT_FALSE(document->isDirty()) << "creating a definition is not an edit";
}

TEST(RobotStudioTest, TheAddLinkCommandGrowsTheDefinitionAndThePanelsSeeTheNewLink)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::LinkListPanel list;
    robotstudio::LinkInfoPanel info;
    list.follow(documents, window);
    info.follow(documents, window);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<robotstudio::AddLinkCommand>(vn::String(u8"add_link")));

    // Creation states the three identity facts - a name, a parent link and the joint kind - and nothing about the
    // joint's placement: an empty parent is the base link's (3.15).
    const auto args = vn::appfw::CommandArguments::fromValues({
        { vn::String(u8"name"), vn::appfw::CommandValue(u8"shoulder") },
        { vn::String(u8"joint"), vn::appfw::CommandValue(u8"revolute") },
    });

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    const auto result = commands.executeCommandAndWait(vn::String(u8"add_link"), args, target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, result.status()) << result.message().as_std_str();

    ASSERT_EQ(2u, document->device()->links().size());
    EXPECT_TRUE(document->isDirty()) << "a definition edit is content, and a save writes it (2.7)";
    EXPECT_FALSE(document->canClose())
      << "a dirty document never closes silently: its type can always write it (a source, or a save-as in its own "
         "format), so the close question turns this refusal into save / discard / cancel (C10)";

    // One row per link: the joint that carries the new link is the edge between the two rows, not a row of its own.
    ASSERT_EQ(2, list.rowCount());
    EXPECT_EQ(QStringLiteral("base"), list.rowText(0));
    EXPECT_EQ(QStringLiteral("shoulder"), list.rowText(1));
    EXPECT_EQ(QStringLiteral("Link"), list.rowKind(1)) << "the kind column states what the link IS, not the joint type";
    EXPECT_EQ(1, list.selectedRow()) << "the command selects the link it just created";

    EXPECT_EQ(QStringLiteral("shoulder"), info.nameField());
    EXPECT_EQ(QStringLiteral("base"), info.valueText("Parent link"))
      << "the parent is stated at creation and read as a fact on the Joint page";
    EXPECT_EQ(QStringLiteral("joint_shoulder"), info.valueText("Parent joint"));
    EXPECT_EQ(QStringLiteral("Revolute"), info.valueText("Type"));
    EXPECT_EQ(QStringLiteral("(0, 0, 1)"), info.valueText("Axis"))
      << "creation states identity only; the axis, limits and pose are the Joint page's facts (3.15)";
    EXPECT_EQ(QStringLiteral("unbounded"), info.valueText("Limits"));
    EXPECT_EQ(QStringLiteral("0.000 °"), info.valueText("Current value"))
      << "the Joint page states a revolute joint in degrees, the unit the form below it uses";
    EXPECT_EQ(1u, view->selectedLink());
}

// The CONTENT of a name is the declaration's fact, not the body's (appfw-command-constraints.md F8): the parameter
// says `min_length = 1`, so an empty name is refused by the funnel with the generated sentence, before the command
// exists, and the body no longer re-asks.
TEST(RobotStudioTest, AnEmptyLinkNameIsRefusedByTheDeclaration)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<robotstudio::AddLinkCommand>(vn::String(u8"add_link")));

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    const auto result = commands.executeCommandAndWait(
      vn::String(u8"add_link"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"name"), vn::appfw::CommandValue(u8"") } }),
      target);

    EXPECT_EQ(vn::appfw::CommandStatus::InvalidArguments, result.status());
    EXPECT_NE(result.message().as_std_str().find("parameter --name expects text of at least 1 character"), std::string::npos)
      << result.message().as_std_str();
    EXPECT_EQ(1u, document->device()->links().size()) << "a refused value never reached the body: the base link is all there is";
    EXPECT_FALSE(document->isDirty()) << "a refused call is not an edit";
}

TEST(RobotStudioTest, TheLinkPanelsFollowThePictureSelection)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    const std::filesystem::path asset   = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-link-panels.rsdev";
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    auto read = robotstudio::kit::readDeviceFile(package);
    ASSERT_NE(nullptr, read.device.get()) << read.reason.as_std_str();

    robotstudio::LoadedDevicePayload payload;
    payload.display_name = vn::String(u8"robot");
    payload.device       = std::shared_ptr<vn::robotics::workcell::Device>(std::move(read.device));
    auto* document       = dynamic_cast<robotstudio::DeviceDocument*>(documents.open(&payload));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::LinkListPanel list;
    robotstudio::LinkInfoPanel info;
    list.follow(documents, window);
    info.follow(documents, window);

    auto*                     device = document->device();
    const auto                links  = device->links();
    ASSERT_GT(links.size(), 2u);
    ASSERT_EQ(static_cast<int>(links.size()), list.rowCount())
      << "one row per link; the carrier joint is the nesting edge, not a row (3.13)";

    // A picked link: the list marks its link row, and the info panel answers for that link.
    view->selectLink(device, 2);
    const QString selected = list.rowText(list.selectedRow());
    EXPECT_EQ(robotstudio::productText(links[2]->name()), selected);
    EXPECT_EQ(robotstudio::productText(links[2]->name()), info.nameField());
    EXPECT_TRUE(info.fieldVisible("Parent joint"));
    EXPECT_TRUE(info.fieldVisible("Type"));
    EXPECT_TRUE(info.fieldVisible("Current value"));

    // A picked DEVICE names its base link, which is what the info panel shows and what the list marks.
    view->selectObject(device);
    EXPECT_EQ(0, list.selectedRow());
    EXPECT_EQ(robotstudio::productText(links.front()->name()), info.nameField());
    EXPECT_FALSE(info.fieldVisible("Parent joint")) << "the base link hangs on no joint";
}

TEST(RobotStudioTest, RenamingALinkKeepsThePosedJoints)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-rename-pose.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* device = document->device();
    auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(device);
    ASSERT_NE(nullptr, motion);

    vn::robotics::kinematics::Q q = motion->lowerBounds();
    ASSERT_FALSE(q.empty());
    for (std::size_t joint = 0; joint < q.size(); ++joint) {
        q[joint] = motion->lowerBounds()[joint] + 0.37 * (motion->upperBounds()[joint] - motion->lowerBounds()[joint]);
    }
    ASSERT_TRUE(robotstudio::kit::applyQ(*motion, q, document->state()).ok);

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerDefinitionCommands(*commands);

    const auto links = device->links();
    ASSERT_GT(links.size(), 2u);
    const vn::String old_name = links[2]->name();

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    const auto result = commands->executeCommandAndWait(
      vn::String(u8"rename_link"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"link"), vn::appfw::CommandValue(old_name) },
                                                { vn::String(u8"name"), vn::appfw::CommandValue(vn::String(u8"renamed_link")) } }),
      target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, result.status()) << result.message().as_std_str();
    EXPECT_TRUE(document->isDirty()) << "a definition edit is content";
    EXPECT_FALSE(document->canClose()) << "a dirty document with a source must not close before it is saved (C10)";

    const auto renamed = device->links();
    EXPECT_TRUE(vn::String(u8"renamed_link") == renamed[2]->name());
    ASSERT_EQ(links.size(), renamed.size());

    // The rename replaced every joint frame; the pose of the joints that still exist is carried by name.
    const vn::robotics::kinematics::Q after = motion->getQ(document->state());
    ASSERT_EQ(q.size(), after.size());
    for (std::size_t joint = 0; joint < q.size(); ++joint) {
        EXPECT_NEAR(q[joint], after[joint], 1.0e-12) << "joint " << joint << " lost its pose on a definition edit";
    }
}

TEST(RobotStudioTest, TheLinkInfoPanelRenamesThroughTheCommandAndRevertsARefusal)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-link-info-edit.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerDefinitionCommands(*commands);

    robotstudio::LinkInfoPanel info;
    info.follow(documents, window);

    auto* device = document->device();
    ASSERT_GT(device->links().size(), 2u);
    view->selectLink(device, 2);
    ASSERT_EQ(robotstudio::productText(device->links()[2]->name()), info.nameField());

    info.renameTo(QStringLiteral("panel_renamed"));
    ASSERT_FALSE(device->links().empty());
    EXPECT_TRUE(vn::String(u8"panel_renamed") == device->links()[2]->name());
    EXPECT_TRUE(document->isDirty());
    EXPECT_EQ(QStringLiteral("panel_renamed"), info.nameField());

    // A taken name is refused by the kit; the panel must put the definition's name back into its field and row.
    info.renameTo(robotstudio::productText(device->links().front()->name()));
    EXPECT_TRUE(vn::String(u8"panel_renamed") == device->links()[2]->name());
    EXPECT_EQ(QStringLiteral("panel_renamed"), info.nameField());
}

TEST(RobotStudioTest, TheSetLinkParentCommandReparentsAndRevertsACycle)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-reparent.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerDefinitionCommands(*commands);

    auto*      device = document->device();
    const auto links  = device->links();
    ASSERT_GT(links.size(), 2u);

    // A joint whose parent and child are both non-base links: that pair is what makes the cycle case real.
    const vn::robotics::workcell::Link* parent = nullptr;
    const vn::robotics::workcell::Link* child  = nullptr;
    for (const vn::rptr<vn::robotics::workcell::Joint> joint : device->joints()) {
        if (joint != nullptr && joint->parentLink() != nullptr && joint->parentLink() != links.front() &&
            joint->childLink() != nullptr) {
            parent = joint->parentLink();
            child  = joint->childLink();
            break;
        }
    }
    ASSERT_NE(nullptr, parent) << "the fixture is a serial chain with an intermediate parent";
    ASSERT_NE(nullptr, child);

    const vn::String parent_name = parent->name();
    const vn::String child_name  = child->name();
    const vn::String base_name   = links.front()->name();

    // The name the intermediate link hangs from, to prove the refused cycle changed nothing.
    vn::String parent_parent_name;
    for (const vn::rptr<vn::robotics::workcell::Joint> joint : device->joints()) {
        if (joint != nullptr && joint->childLink() != nullptr && joint->childLink()->name() == parent_name &&
            joint->parentLink() != nullptr) {
            parent_parent_name = joint->parentLink()->name();
        }
    }
    ASSERT_FALSE(parent_parent_name.empty());

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    // The link information panel states a parent as a fact and dispatches nothing: creation fixes it, and the command
    // is the one path that moves a link. A cycle is refused by the kit, so the chain closes nowhere and the document
    // never turns dirty.
    const auto refused = commands->executeCommandAndWait(
      vn::String(u8"set_link_parent"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"link"), vn::appfw::CommandValue(parent_name) },
                                                { vn::String(u8"parent"), vn::appfw::CommandValue(child_name) } }),
      target);
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, refused.status());
    EXPECT_FALSE(refused.message().empty()) << "the refusal names the cycle";
    EXPECT_FALSE(document->isDirty());
    for (const vn::rptr<vn::robotics::workcell::Joint> joint : device->joints()) {
        if (joint != nullptr && joint->childLink() != nullptr && joint->childLink()->name() == parent_name) {
            ASSERT_NE(nullptr, joint->parentLink());
            EXPECT_TRUE(parent_parent_name == joint->parentLink()->name()) << "the chain did not close";
        }
    }

    // A legal move installs once: the child now hangs from the base link and the carrier joint kept its name.
    const auto moved = commands->executeCommandAndWait(
      vn::String(u8"set_link_parent"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"link"), vn::appfw::CommandValue(child_name) },
                                                { vn::String(u8"parent"), vn::appfw::CommandValue(base_name) } }),
      target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, moved.status()) << moved.message().as_std_str();
    EXPECT_TRUE(document->isDirty());

    const vn::robotics::workcell::Joint* carrier = nullptr;
    for (const vn::rptr<vn::robotics::workcell::Joint> joint : device->joints()) {
        if (joint != nullptr && joint->childLink() != nullptr && joint->childLink()->name() == child_name) {
            carrier = joint;
        }
    }
    ASSERT_NE(nullptr, carrier);
    ASSERT_NE(nullptr, carrier->parentLink());
    EXPECT_TRUE(vn::String(base_name) == carrier->parentLink()->name());
}

TEST(RobotStudioTest, TheTeachingPanelGivesAnUnboundedJointTheEditorsRange)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    // A robot whose only moving joint states no limits: the model's (0, 0) pair means unbounded, and a slider still
    // needs a range, so the panel gives it the range its TYPE is taught in.
    const robotstudio::kit::DeviceKindInfo* manipulator = robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    ASSERT_NE(nullptr, manipulator);
    auto built = manipulator->create(vn::String(u8"teach"));
    ASSERT_NE(nullptr, built.get());
    robotstudio::kit::LinkSpec spec;
    spec.name   = vn::String(u8"arm");
    spec.parent = vn::String(u8"base");
    spec.joint  = robotstudio::kit::LinkJoint::Revolute;
    spec.offset = vn::math::Vec3d(0.0, 0.0, 100.0);
    robotstudio::kit::DefinitionEditResult edit = robotstudio::kit::addLink(*built, spec);
    ASSERT_NE(nullptr, edit.definition.get()) << edit.reason.as_std_str();
    ASSERT_NO_THROW(built->init(std::move(edit.definition)));

    auto  cell = std::make_shared<vn::robotics::workcell::Workcell>();
    cell->setName(vn::String(u8"cell"));
    auto* device = cell->addObject(std::move(built));
    ASSERT_NE(nullptr, device);

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);

    auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(device);
    ASSERT_NE(nullptr, motion);
    ASSERT_EQ(1u, motion->lowerBounds().size()) << "a (0, 0) limit pair still is one degree of freedom";
    ASSERT_EQ(1, panel.sliderCount()) << "one slider per degree of freedom";
    EXPECT_EQ(QString(), panel.messageText()) << "a scene with a motion device shows sliders, not a sentence";
    EXPECT_EQ(QStringLiteral("teach"), panel.deviceLabel(0));
    EXPECT_EQ(QStringLiteral("DoF 1"), panel.jointLabel(0)) << "a row is captioned by its ordinal, not by its joint's name";
    EXPECT_FALSE(panel.deviceSeparated(0)) << "the only device needs no rule to separate it from another";

    panel.setJointValue(0, 0.5);
    const vn::robotics::kinematics::Q posed = motion->getQ(document->state());
    ASSERT_EQ(1u, posed.size());
    EXPECT_NEAR(0.5, posed[0], 1.0e-3) << "an unbounded joint must be poseable (the slider quantizes its range)";
    EXPECT_TRUE(document->isDirty()) << "a workcell package stores joint values";

    // A device that leaves the scene takes its rows with it: the panel follows the device SET, not only their pose.
    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerSceneCommands(*commands);

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;
    const auto removed = commands->executeCommandAndWait(
      vn::String(u8"remove_object"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"object"), vn::appfw::CommandValue(vn::String(u8"teach")) } }),
      target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, removed.status()) << removed.message().as_std_str();

    EXPECT_EQ(0, panel.sliderCount());
    EXPECT_EQ(QStringLiteral("No motion device in this scene"), panel.messageText());
}

TEST(RobotStudioTest, TheTeachingPanelNumbersEachDevicesRowsFromOne)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto* document = openWorkcellDocument(documents, cellWithTwoRobots(u8"alpha", u8"beta"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(2, panel.deviceCount());
    ASSERT_EQ(2, panel.sliderCount()) << "one row per degree of freedom, across both devices";
    EXPECT_EQ(QStringLiteral("alpha"), panel.deviceLabel(0));
    EXPECT_EQ(QStringLiteral("beta"), panel.deviceLabel(1));
    EXPECT_EQ(QStringLiteral("DoF 1"), panel.jointLabel(0));
    EXPECT_EQ(QStringLiteral("DoF 1"), panel.jointLabel(1)) << "each device numbers its rows from one";
    EXPECT_TRUE(panel.deviceSeparated(0)) << "a second device's rows are separated from the first's";
    EXPECT_TRUE(panel.deviceSeparated(1));
}

TEST(RobotStudioTest, TheTeachingPanelEndEffectorModeShowsPoseRowsPerDevice)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto* document = openWorkcellDocument(documents, cellWithIrbRobot(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(1, panel.deviceCount());
    ASSERT_GT(panel.sliderCount(), 0);
    EXPECT_FALSE(panel.isEndEffectorMode()) << "a scene opens in joint teaching";

    panel.setEndEffectorMode(true);
    EXPECT_TRUE(panel.isEndEffectorMode());
    EXPECT_EQ(6, panel.sliderCount()) << "one pose group per device: X, Y, Z, RX, RY, RZ";
    EXPECT_EQ(QStringLiteral("X"), panel.jointLabel(0));
    EXPECT_EQ(QStringLiteral("RZ"), panel.jointLabel(5));
    EXPECT_TRUE(panel.sliderText(0).endsWith(QStringLiteral(" mm"))) << "a position is stated in millimetres";
    EXPECT_TRUE(panel.sliderText(3).endsWith(QStringLiteral(" °"))) << "a rotation is stated in degrees";
    ASSERT_GT(panel.sliderValueWidth(0), 0);
    for (int row = 1; row < panel.sliderCount(); ++row) {
        EXPECT_EQ(panel.sliderValueWidth(0), panel.sliderValueWidth(row))
          << "one value column for the rows on screen, so a position and a rotation line up (row " << row << ")";
    }
    EXPECT_TRUE(panel.controlsSeparated()) << "the mode and reference pickers are a block above the rows";
    EXPECT_EQ(QString(), panel.messageText()) << "a scene with a device shows rows, not a sentence";
    EXPECT_EQ(QString(), panel.deviceNote(0)) << "the IRB fixture carries a Pieper solver";
    ASSERT_GE(panel.referenceFrameCount(), 1);
    EXPECT_EQ(QStringLiteral("World"), panel.referenceFrameText()) << "the world frame is the default reference";
}

TEST(RobotStudioTest, TheTeachingPanelSolvesThePoseItsRowsState)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto  cell     = cellWithIrbRobot();
    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* motion = firstMotionDevice(*cell);
    ASSERT_NE(nullptr, motion);
    ASSERT_NE(nullptr, motion->getEnd(0));

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    panel.setEndEffectorMode(true);
    ASSERT_EQ(6, panel.sliderCount());

    // A target the chain reaches by construction: pose the state at q1, read the end pose, and restore q0 silently.
    const vn::robotics::kinematics::Q q0 = motion->getQ(document->state());
    vn::robotics::kinematics::Q       q1 = q0;
    ASSERT_FALSE(q1.empty());
    double delta = 0.05;
    if (q1[0] + delta > motion->upperBounds()[0]) {
        delta = -delta;
    }
    q1[0] += delta;
    ASSERT_TRUE(robotstudio::kit::applyQ(*motion, q1, document->state()).ok);
    const std::array<double, 6> target =
      poseComponentsOf(vn::robotics::kinematics::Frame::frameInFrame(motion->getEnd(0), cell->worldFrame(), document->state()));
    ASSERT_TRUE(robotstudio::kit::applyQ(*motion, q0, document->state()).ok);
    EXPECT_FALSE(document->isDirty()) << "the fixture setup writes no content";

    panel.setEndPose(0, target);

    EXPECT_TRUE(document->isDirty()) << "an end-effector pose is a joint write, and a scene stores it";
    EXPECT_GE(panel.endSolutionCount(0), 1);
    const vn::robotics::kinematics::Q reached = motion->getQ(document->state());
    ASSERT_EQ(q1.size(), reached.size());
    for (std::size_t joint = 0; joint < q1.size(); ++joint) {
        EXPECT_NEAR(q1[joint], reached[joint], 1.0e-3) << "the nearest listed solution is the pose the rows state";
    }
    EXPECT_NEAR(target[0], panel.sliderValue(0), 1.0e-3) << "the rows move to the achieved pose";
}

TEST(RobotStudioTest, TheTeachingPanelRestatesThePoseInAnotherReferenceFrame)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto cell    = cellWithIrbRobot();
    auto fixture = std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"fixture"));
    fixture->setBaseTransform(vn::math::Isometry3d(vn::math::Point3d(100.0, 0.0, 0.0), vn::math::Quatd()));
    auto* fixture_object = cell->addObject(std::move(fixture));
    ASSERT_NE(nullptr, fixture_object);

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* motion = firstMotionDevice(*cell);
    ASSERT_NE(nullptr, motion);

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    panel.setEndEffectorMode(true);
    ASSERT_GE(panel.referenceFrameCount(), 3) << "the world, the device and the fixture";

    int fixture_index = -1;
    for (int index = 0; index < panel.referenceFrameCount(); ++index) {
        panel.setReferenceFrameIndex(index);
        if (panel.referenceFrameText() == QStringLiteral("fixture")) {
            fixture_index = index;
            break;
        }
    }
    ASSERT_GE(fixture_index, 0);

    const std::array<double, 6> expected =
      poseComponentsOf(vn::robotics::kinematics::Frame::frameInFrame(motion->getEnd(0), fixture_object->baseFrame(), document->state()));
    EXPECT_NEAR(expected[0], panel.sliderValue(0), 1.0e-6) << "the same pose is restated in the chosen frame";
    EXPECT_NEAR(expected[1], panel.sliderValue(1), 1.0e-6);
    EXPECT_NEAR(expected[2], panel.sliderValue(2), 1.0e-6);
}

TEST(RobotStudioTest, TheTeachingPanelGoesHomeAndStoresAHome)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto  cell     = cellWithIrbRobot();
    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* motion = firstMotionDevice(*cell);
    ASSERT_NE(nullptr, motion);
    ASSERT_FALSE(motion->homeQ().empty());

    vn::appfw::CommandManager* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerSceneCommands(*commands);

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(1, panel.deviceCount());
    view->selectObject(motion);

    // A pose away from home, then the verb returns the device to the home the definition states.
    const vn::robotics::kinematics::Q home = motion->homeQ();
    panel.setJointValue(0, home[0] + 0.2);
    ASSERT_NE(home[0], motion->getQ(document->state())[0]);

    panel.goHome();
    const vn::robotics::kinematics::Q went_home = motion->getQ(document->state());
    ASSERT_EQ(home.size(), went_home.size());
    for (std::size_t joint = 0; joint < home.size(); ++joint) {
        EXPECT_NEAR(home[joint], went_home[joint], 1.0e-12);
    }
    EXPECT_TRUE(document->isDirty()) << "a home move poses the scene, and a scene stores the pose";

    // The current pose becomes the home the scene stores, and a later move away returns to it.
    panel.setJointValue(0, went_home[0] + 0.2);
    const vn::robotics::kinematics::Q stored = motion->getQ(document->state());
    view->selectObject(motion);
    panel.setAsHome();
    ASSERT_EQ(stored.size(), motion->homeQ().size());
    EXPECT_TRUE(motion->homeQ() == stored) << "set_home stores the current configuration";

    panel.setJointValue(0, stored[0] + 0.2);
    panel.goHome();
    const vn::robotics::kinematics::Q returned = motion->getQ(document->state());
    for (std::size_t joint = 0; joint < stored.size(); ++joint) {
        EXPECT_NEAR(stored[joint], returned[joint], 1.0e-12);
    }
}

TEST(RobotStudioTest, TheTeachingPanelStatesARevoluteJointInDegrees)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    // One revolute joint that states no limits: the row is taught over +-360 degrees.
    robotstudio::kit::LinkSpec arm;
    arm.name   = vn::String(u8"arm");
    arm.parent = vn::String(u8"base");
    arm.joint  = robotstudio::kit::LinkJoint::Revolute;
    arm.offset = vn::math::Vec3d(0.0, 0.0, 100.0);
    auto cell  = cellWithRobot(u8"teach", { arm });

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(1, panel.sliderCount());

    EXPECT_EQ(QStringLiteral("0.000 °"), panel.sliderText(0))
      << "a revolute joint is stated in degrees, the unit the link form uses (2.29)";

    panel.setJointValue(0, 3.14159265358979323846 / 2.0);
    EXPECT_EQ(QStringLiteral("90.000 °"), panel.sliderText(0)) << "half pi is ninety degrees, not 1.571";

    const auto* motion =
      dynamic_cast<const vn::robotics::workcell::MotionDevice*>(cell->findObject(vn::String(u8"teach")));
    ASSERT_NE(nullptr, motion);
    EXPECT_NEAR(3.14159265358979323846 / 2.0, motion->getQ(document->state())[0], 1.0e-12)
      << "the row still writes the model's unit";
}

TEST(RobotStudioTest, AValueTypedIntoATeachingRowIsWrittenExactly)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    // A 20 m slide: the slider's ten thousand steps are two millimetres apart, so only an entry reaches 123.456 mm.
    robotstudio::kit::LinkSpec slide;
    slide.name   = vn::String(u8"slide");
    slide.parent = vn::String(u8"base");
    slide.joint  = robotstudio::kit::LinkJoint::Prismatic;
    slide.axis   = vn::math::Vec3d(0.0, 0.0, 1.0);
    slide.lower  = -10000.0;
    slide.upper  = 10000.0;
    auto cell    = cellWithRobot(u8"axis", { slide });

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(1, panel.sliderCount());
    EXPECT_EQ(QStringLiteral("0.000 mm"), panel.sliderText(0)) << "a prismatic joint is stated in millimetres";

    panel.setJointValue(0, 123.456);
    EXPECT_EQ(QStringLiteral("123.456 mm"), panel.sliderText(0));

    const auto* motion =
      dynamic_cast<const vn::robotics::workcell::MotionDevice*>(cell->findObject(vn::String(u8"axis")));
    ASSERT_NE(nullptr, motion);
    EXPECT_NEAR(123.456, motion->getQ(document->state())[0], 1.0e-9)
      << "an entry is not quantized to the slider's step (2.29)";
}

TEST(RobotStudioTest, ScrollingOverATeachingRowDoesNotPoseTheScene)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::kit::LinkSpec arm;
    arm.name   = vn::String(u8"arm");
    arm.parent = vn::String(u8"base");
    arm.joint  = robotstudio::kit::LinkJoint::Revolute;
    auto cell  = cellWithRobot(u8"teach", { arm });

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(1, panel.sliderCount());

    QSlider* slider = panel.sliderWidget(0);
    ASSERT_NE(nullptr, slider);
    const double before = panel.sliderValue(0);

    QWheelEvent wheel(QPointF(10.0, 10.0), QPointF(10.0, 10.0), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(slider, &wheel);

    EXPECT_EQ(before, panel.sliderValue(0)) << "a wheel over a row is a scroll meant for the dock (2.30)";
    EXPECT_FALSE(document->isDirty()) << "no scroll may pose a scene";
}

TEST(RobotStudioTest, ASceneWithOnlyFixedJointsSaysThereIsNoMovableJoint)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    // A fresh definition is one base link with no joint: a motion device with nothing to teach.
    auto cell = cellWithRobot(u8"fixture", {});

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(0, panel.deviceCount()) << "a device with no degree of freedom has no row";
    EXPECT_EQ(0, panel.sliderCount());
    EXPECT_EQ(QStringLiteral("No movable joint in this scene"), panel.messageText())
      << "a device exists; what it lacks is a movable joint (2.31)";
}

TEST(RobotStudioTest, ATeachingKeyBurstWritesTheSceneOnce)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::kit::LinkSpec arm;
    arm.name   = vn::String(u8"arm");
    arm.parent = vn::String(u8"base");
    arm.joint  = robotstudio::kit::LinkJoint::Revolute;
    auto cell  = cellWithRobot(u8"teach", { arm });

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(1, panel.sliderCount());

    int writes = 0;
    [[maybe_unused]] const vn::Connection counted =
      document->changed.connect([&writes](vn::appfw::ContentDocument&) { ++writes; });

    QSlider* slider = panel.sliderWidget(0);
    ASSERT_NE(nullptr, slider);
    for (int press = 0; press < 5; ++press) {
        QKeyEvent key(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
        QCoreApplication::sendEvent(slider, &key);
    }
    EXPECT_EQ(0, writes) << "a key step has no release, so the row coalesces its burst instead of writing per repeat";

    QElapsedTimer clock;
    clock.start();
    while (writes == 0 && clock.elapsed() < 2000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    EXPECT_EQ(1, writes) << "one gesture is one content change (2.30)";
}

// A DRAG IS LIVE BETWEEN THE CLICKS OF THE HANDS ON IT: every move poses the picture through the document's preview
// arm - the state moves, the scene's graph is re-posed and nothing is written - and the release is the gesture's one
// content write. A scene that rebuilt itself and turned dirty per mouse move would be the cost the row exists to avoid
// (2.30, `G10`).
TEST(RobotStudioTest, ATeachingDragPosesTheSceneLiveAndWritesOnceWhenTheHandLetsGo)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::kit::LinkSpec arm;
    arm.name   = vn::String(u8"arm");
    arm.parent = vn::String(u8"base");
    arm.joint  = robotstudio::kit::LinkJoint::Revolute;
    auto cell  = cellWithRobot(u8"teach", { arm });

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::TeachingPanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(1, panel.sliderCount());

    int writes = 0;
    [[maybe_unused]] const vn::Connection counted =
      document->changed.connect([&writes](vn::appfw::ContentDocument&) { ++writes; });

    QSlider* slider = panel.sliderWidget(0);
    ASSERT_NE(nullptr, slider);
    const double before = panel.sliderValue(0);

    // The hand takes the groove and moves five times; the row is never released.
    slider->setSliderDown(true);
    for (int step = 1; step <= 5; ++step) {
        slider->setValue(5200 + step * 300);
    }
    EXPECT_NE(before, panel.sliderValue(0)) << "the row follows the hand";
    EXPECT_FALSE(document->isDirty()) << "a preview poses the picture; the release is the content change";
    EXPECT_EQ(0, writes) << "a preview announces poseChanged, never changed";

    // The PICTURE follows too, not only the slider: the document's state holds the dragged configuration already.
    const robotstudio::SceneSource source = document->sceneSource();
    ASSERT_NE(nullptr, source.state);
    const vn::robotics::workcell::MotionDevice* motion = nullptr;
    for (const vn::rptr<const vn::robotics::workcell::SceneObject> object : source.objects) {
        motion = dynamic_cast<const vn::robotics::workcell::MotionDevice*>(object);
        if (motion != nullptr) {
            break;
        }
    }
    ASSERT_NE(nullptr, motion);
    const vn::robotics::kinematics::Q dragged = motion->getQ(*source.state);
    ASSERT_FALSE(dragged.empty());
    EXPECT_NE(0.0, dragged.front()) << "the scene was posed live, before the release";

    // Letting go is the one write the gesture makes.
    slider->setSliderDown(false);
    slider->sliderReleased();
    EXPECT_TRUE(document->isDirty());
    EXPECT_EQ(1, writes) << "one drag is one content change (2.30)";
}

TEST(RobotStudioTest, TheBaseLinkShowsNoBlankJointPage)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-joint-page.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::LinkInfoPanel info;
    info.follow(documents, window);

    auto* device = document->device();
    ASSERT_GT(device->links().size(), 2u);

    view->selectObject(device);
    EXPECT_FALSE(info.jointPageVisible()) << "the base link hangs on no joint, so its page has no fact (2.31)";

    view->selectLink(device, 2);
    EXPECT_TRUE(info.jointPageVisible()) << "a link that hangs on a joint keeps the page";
}

TEST(RobotStudioTest, TheLinkFactsAndTheLinkFormStateOneJointInOneUnit)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-joint-units.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerDefinitionCommands(*commands);

    robotstudio::LinkInfoPanel info;
    info.follow(documents, window);

    auto* device = document->device();
    auto  links   = device->links();
    std::uint32_t index = robotstudio::kNoLink;
    for (std::uint32_t candidate = 0; candidate < links.size(); ++candidate) {
        const auto* carrier = robotstudio::kit::carrierJoint(*device, *links[candidate]);
        if (carrier != nullptr && carrier->dofInfos().size() == 1 &&
            carrier->dofInfos().front().type == vn::robotics::kinematics::DofType::RevoluteJoint) {
            index = candidate;
            break;
        }
    }
    ASSERT_NE(robotstudio::kNoLink, index) << "the fixture has a revolute joint to state";
    view->selectLink(device, index);

    // A limit typed in the form is in degrees, and an interval stated backwards is the same interval.
    info.putJointLimits(33.0, -33.0);
    info.applyJointEdit();

    EXPECT_EQ(QStringLiteral("[-33.000 °, 33.000 °]"), info.valueText("Limits"))
      << "the Joint page and the form below it state one joint in one unit (2.29, 2.31)";
    EXPECT_TRUE(document->isDirty());

    links = device->links();
    ASSERT_GT(links.size(), index);
    const vn::robotics::workcell::Joint* joint = robotstudio::kit::carrierJoint(*device, *links[index]);
    ASSERT_NE(nullptr, joint);
    ASSERT_EQ(1u, joint->dofInfos().size());
    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    EXPECT_TRUE(joint->dofInfos().front().isBounded()) << "a stated interval never becomes 'unbounded'";
    EXPECT_NEAR(-33.0 * kDegToRad, joint->dofInfos().front().lower, 1.0e-12);
    EXPECT_NEAR(33.0 * kDegToRad, joint->dofInfos().front().upper, 1.0e-12);

    // The dynamic limits are stated in the same unit: a velocity typed in degrees/s is stored in radians/s.
    info.putJointVelocity(90.0);
    info.putJointAcceleration(180.0);
    info.applyJointEdit();

    links = device->links();
    ASSERT_GT(links.size(), index);
    joint = robotstudio::kit::carrierJoint(*device, *links[index]);
    ASSERT_NE(nullptr, joint);
    ASSERT_EQ(1u, joint->dofInfos().size());
    EXPECT_NEAR(90.0 * kDegToRad, joint->dofInfos().front().velocity_limit, 1.0e-9);
    EXPECT_NEAR(180.0 * kDegToRad, joint->dofInfos().front().acceleration_limit, 1.0e-9);
}

TEST(RobotStudioTest, TheLinkInfoPanelKeepsATypedNameWhileTheDefinitionChanges)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-joint-draft.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerMaterialCommands(*commands);

    robotstudio::LinkInfoPanel info;
    info.follow(documents, window);

    auto* device = document->device();
    ASSERT_GT(device->links().size(), 2u);
    view->selectLink(device, 2);
    ASSERT_EQ(robotstudio::productText(device->links()[2]->name()), info.nameField());

    info.putNameText(QStringLiteral("typed_but_not_committed"));

    // Another surface commits a definition edit - the library grows - while the draft is still in the field.
    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;
    const auto grown = commands->executeCommandAndWait(
      vn::String(u8"add_material"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"name"), vn::appfw::CommandValue(u8"draft_paint") } }), target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, grown.status()) << grown.message().as_std_str();

    EXPECT_EQ(QStringLiteral("typed_but_not_committed"), info.nameField())
      << "a content change moves the baseline; it does not throw away a draft (2.31)";
}

TEST(RobotStudioTest, RemovingALinkRefusesAParentAndDropsAStaleSelection)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-remove-link.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerDefinitionCommands(*commands);

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    auto*              device = document->device();
    const auto         links  = device->links();
    const auto         joints = device->joints();
    ASSERT_GT(links.size(), 3u);
    ASSERT_FALSE(joints.empty());

    const vn::robotics::workcell::Link* parent = nullptr;
    for (const vn::rptr<vn::robotics::workcell::Joint> joint : joints) {
        if (joint != nullptr && joint->parentLink() != nullptr && joint->parentLink() != links.front()) {
            parent = joint->parentLink();
            break;
        }
    }
    ASSERT_NE(nullptr, parent);

    const auto refused = commands->executeCommandAndWait(
      vn::String(u8"remove_link"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"link"), vn::appfw::CommandValue(parent->name()) } }), target);
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, refused.status());
    EXPECT_FALSE(refused.message().empty());
    EXPECT_EQ(links.size(), device->links().size()) << "a refused edit changes nothing";

    const vn::robotics::workcell::Link* leaf = nullptr;
    for (const vn::rptr<vn::robotics::workcell::Link> candidate : links) {
        if (candidate == nullptr || candidate == links.front()) {
            continue;
        }
        const bool is_parent = std::any_of(joints.begin(), joints.end(), [candidate](const auto& joint) {
            return joint != nullptr && joint->parentLink() == candidate;
        });
        if (!is_parent) {
            leaf = candidate;
        }
    }
    ASSERT_NE(nullptr, leaf) << "the fixture is a serial chain ending in a childless link";

    std::uint32_t leaf_index = 0;
    for (std::size_t index = 0; index < links.size(); ++index) {
        if (links[index] == leaf) {
            leaf_index = static_cast<std::uint32_t>(index);
            break;
        }
    }
    view->selectLink(device, leaf_index);
    const auto removed = commands->executeCommandAndWait(
      vn::String(u8"remove_link"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"link"), vn::appfw::CommandValue(leaf->name()) } }), target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, removed.status()) << removed.message().as_std_str();

    EXPECT_EQ(links.size() - 1, device->links().size());
    EXPECT_TRUE(document->isDirty());
    EXPECT_EQ(device, view->selectedObject()) << "the removed link cannot stay selected";
    EXPECT_EQ(robotstudio::SceneRenderView::kNoLink, view->selectedLink());
}

TEST(RobotStudioTest, TheStructurePanelRenamesAnObjectThroughTheCommandAndKeepsARefusal)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::SceneObjectTreePanel panel;
    panel.follow(documents, window);

    auto* document = openWorkcellDocument(documents, cellWithMountedPart(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerSceneCommands(*commands);

    auto* part = document->workcell()->findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, part);
    view->selectObject(part);

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    // `object` is left out: the picture's selection names what is renamed, the rule the panel's menu relies on.
    const auto renamed = commands->executeCommandAndWait(
      vn::String(u8"rename_object"), vn::appfw::CommandArguments::fromValues({ { vn::String(u8"name"), vn::appfw::CommandValue(u8"fixture") } }),
      target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, renamed.status()) << renamed.message().as_std_str();
    EXPECT_NE(nullptr, document->workcell()->findObject(vn::String(u8"fixture")));
    EXPECT_EQ(nullptr, document->workcell()->findObject(vn::String(u8"part")));
    EXPECT_TRUE(document->isDirty());
    EXPECT_EQ(QStringLiteral("fixture"), panel.rowText(2));

    // A name another object holds is refused and changes nothing.
    const auto refused = commands->executeCommandAndWait(
      vn::String(u8"rename_object"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"name"), vn::appfw::CommandValue(vn::String(u8"table")) } }), target);
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, refused.status());
    EXPECT_FALSE(refused.message().empty());
    EXPECT_NE(nullptr, document->workcell()->findObject(vn::String(u8"fixture")));
    EXPECT_EQ(QStringLiteral("fixture"), panel.rowText(2));
}

TEST(RobotStudioTest, TheStructurePanelRemovesTheRowItWasAskedAndDropsTheSelection)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::SceneObjectTreePanel panel;
    panel.follow(documents, window);

    auto* document = openWorkcellDocument(documents, cellWithMountedPart(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerSceneCommands(*commands);

    auto* part = document->workcell()->findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, part);
    panel.clickRow(2);
    ASSERT_EQ(part, view->selectedObject());

    // The context menu's Remove entry for the same row: the panel dispatches `remove_object` with the row's name.
    ASSERT_TRUE(panel.removeObjectRow(2));

    EXPECT_EQ(nullptr, document->workcell()->findObject(vn::String(u8"part"))) << "the object and its subtree are gone";
    EXPECT_NE(nullptr, document->workcell()->findObject(vn::String(u8"table")));
    EXPECT_EQ(2, panel.rowCount()) << "the world row and the surviving object";
    EXPECT_EQ(nullptr, view->selectedObject()) << "a selection whose object was removed cannot stay";
    EXPECT_TRUE(document->isDirty());
}

TEST(RobotStudioTest, TheMountCommandReParentsTheSelectedObjectAndRefusesACycle)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::SceneObjectTreePanel panel;
    panel.follow(documents, window);

    auto* document = openWorkcellDocument(documents, cellWithMountedPart(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerSceneCommands(*commands);

    auto* table = document->workcell()->findObject(vn::String(u8"table"));
    auto* part  = document->workcell()->findObject(vn::String(u8"part"));
    ASSERT_NE(nullptr, table);
    ASSERT_NE(nullptr, part);

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    // An empty `parent` is the world frame: the two objects become sibling roots.
    view->selectObject(part);
    const auto to_world = commands->executeCommandAndWait(
      vn::String(u8"mount_object"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"parent"), vn::appfw::CommandValue(vn::String{}) } }), target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, to_world.status()) << to_world.message().as_std_str();
    EXPECT_EQ(nullptr, part->parentObject());
    EXPECT_TRUE(document->isDirty());

    // A named parent mounts it back on the table's base frame; the tree shows the same nesting.
    const auto onto_table = commands->executeCommandAndWait(
      vn::String(u8"mount_object"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"parent"), vn::appfw::CommandValue(vn::String(u8"table")) } }), target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, onto_table.status()) << onto_table.message().as_std_str();
    EXPECT_EQ(table, part->parentObject());
    ASSERT_EQ(3, panel.rowCount());
    EXPECT_EQ(QStringLiteral("world"), panel.rowText(0));
    EXPECT_EQ(QStringLiteral("table"), panel.rowText(1));
    EXPECT_EQ(QStringLiteral("part"), panel.rowText(2));

    // Repeating the same mount changes nothing and says so.
    const auto repeated = commands->executeCommandAndWait(
      vn::String(u8"mount_object"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"parent"), vn::appfw::CommandValue(vn::String(u8"table")) } }), target);
    EXPECT_EQ(vn::appfw::CommandStatus::Success, repeated.status());
    EXPECT_FALSE(repeated.message().empty());

    // A cycle is refused: the part hangs on the table, so mounting the table on the part would put it inside its own
    // subtree.
    view->selectObject(table);
    const auto cycle = commands->executeCommandAndWait(
      vn::String(u8"mount_object"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"parent"), vn::appfw::CommandValue(vn::String(u8"part")) } }), target);
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, cycle.status());
    EXPECT_FALSE(cycle.message().empty());
    EXPECT_EQ(nullptr, table->parentObject()) << "a refused mount leaves the frame tree as it was";
}

TEST(RobotStudioTest, ImportingAMeshThroughTheCommandAddsOneRigidObject)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::SceneObjectTreePanel panel;
    panel.follow(documents, window);

    auto* document = openWorkcellDocument(documents, cellWithMountedPart(), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerSceneCommands(*commands);

    const std::filesystem::path mesh_path = std::filesystem::temp_directory_path() / "robotstudio-import.stl";
    {
        std::ofstream mesh_file(mesh_path);
        mesh_file << "solid t\n"
                     "facet normal 0 0 1\n"
                     "  outer loop\n"
                     "    vertex 0 0 0\n"
                     "    vertex 1 0 0\n"
                     "    vertex 0 1 0\n"
                     "  endloop\n"
                     "endfacet\n"
                     "endsolid t\n";
    }

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    // The read hops to a worker, so the task is driven by the dispatcher's pump (a plain `.result()` would deadlock).
    const auto imported = vn::appfw::MainThreadDispatcher::runToCompletion(commands->executeCommandAsync(
      vn::String(u8"add_rigid_object"),
      vn::appfw::CommandArguments::fromValues(
        { { vn::String(u8"input"), vn::appfw::CommandValue(vn::String::fromLocal8Bit(mesh_path.string().c_str())) },
          { vn::String(u8"name"), vn::appfw::CommandValue(u8"bracket") },
          { vn::String(u8"parent"), vn::appfw::CommandValue(vn::String(u8"table")) } }),
      target));
    ASSERT_EQ(vn::appfw::CommandStatus::Success, imported.status()) << imported.message().as_std_str();

    auto* added = dynamic_cast<vn::robotics::workcell::RigidObject*>(document->workcell()->findObject(vn::String(u8"bracket")));
    ASSERT_NE(nullptr, added);
    EXPECT_EQ(1u, added->visuals().size());
    EXPECT_EQ(document->workcell()->findObject(vn::String(u8"table")), added->parentObject());
    EXPECT_EQ(4, panel.rowCount()) << "the world row, the table, the part and the imported bracket";
    EXPECT_EQ(added, view->selectedObject()) << "the import selects what it added";
    EXPECT_TRUE(document->isDirty());

    std::filesystem::remove(mesh_path);
}

TEST(RobotStudioTest, ImportingADeviceThroughTheCommandAddsOneRobotToTheScene)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    auto* document = openWorkcellDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerSceneCommands(*commands);

    const std::filesystem::path asset =
      std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    ASSERT_TRUE(std::filesystem::exists(asset));

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    // The read hops to a worker, so the task is driven by the dispatcher's pump. The dialog's name is what the instance
    // is called; the package names one only when no name is stated (2.43).
    const auto imported = vn::appfw::MainThreadDispatcher::runToCompletion(commands->executeCommandAsync(
      vn::String(u8"add_device"),
      vn::appfw::CommandArguments::fromValues(
        { { vn::String(u8"input"), vn::appfw::CommandValue(vn::String::fromLocal8Bit(asset.string().c_str())) },
          { vn::String(u8"name"), vn::appfw::CommandValue(u8"robot_a") },
          { vn::String(u8"parent"), vn::appfw::CommandValue(vn::String(u8"part")) } }),
      target));
    ASSERT_EQ(vn::appfw::CommandStatus::Success, imported.status()) << imported.message().as_std_str();

    // The cell held one part; the device is its second object, mounted on the part and selected by the import.
    ASSERT_EQ(2u, document->workcell()->objects().size());
    const auto* device = dynamic_cast<const vn::robotics::workcell::Device*>(view->selectedObject());
    ASSERT_NE(nullptr, device) << "the import selects the device it added";
    EXPECT_EQ(vn::String(u8"robot_a"), device->name()) << "the stated name is the instance's identity";
    EXPECT_EQ(document->workcell()->findObject(device->name()), device);
    EXPECT_EQ(document->workcell()->findObject(vn::String(u8"part")), device->parentObject());
    EXPECT_FALSE(device->links().empty()) << "the definition the package states came with it";
    EXPECT_TRUE(document->isDirty());
}

TEST(RobotStudioTest, CreatingACoordinateThroughTheCommandAddsAReferenceFrameToTheScene)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::SceneObjectTreePanel panel;
    panel.follow(documents, window);

    auto* document = openWorkcellDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerSceneCommands(*commands);

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    const auto created = commands->executeCommandAndWait(
      vn::String(u8"add_coordinate"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"name"), vn::appfw::CommandValue(u8"pedestal") },
                                                { vn::String(u8"parent"), vn::appfw::CommandValue(u8"part") } }),
      target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, created.status()) << created.message().as_std_str();

    // A coordinate is a scene object of its own kind: named, mounted on the frame tree and selected by the creation.
    auto* coordinate =
      dynamic_cast<vn::robotics::workcell::Coordinate*>(document->workcell()->findObject(vn::String(u8"pedestal")));
    ASSERT_NE(nullptr, coordinate);
    EXPECT_EQ(document->workcell()->findObject(vn::String(u8"part")), coordinate->parentObject());
    EXPECT_EQ(coordinate, view->selectedObject()) << "the creation selects what it added";
    EXPECT_TRUE(document->isDirty()) << "a coordinate's frame is scene content";
    ASSERT_EQ(3, panel.rowCount()) << "the world row, the part and the coordinate";
    EXPECT_EQ(QStringLiteral("pedestal"), panel.rowText(2));
    EXPECT_EQ(QStringLiteral("Coordinate"), panel.rowKind(2)) << "the row names its own kind (G12)";

    // A name the scene already uses is refused, and nothing is added.
    const auto refused = commands->executeCommandAndWait(
      vn::String(u8"add_coordinate"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"name"), vn::appfw::CommandValue(u8"pedestal") } }),
      target);
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, refused.status());
    EXPECT_FALSE(refused.message().empty());
    EXPECT_EQ(2u, document->workcell()->objects().size());

    // The name is required: a coordinate has no other identity.
    const auto unnamed =
      commands->executeCommandAndWait(vn::String(u8"add_coordinate"), vn::appfw::CommandArguments::fromValues({}), target);
    EXPECT_EQ(vn::appfw::CommandStatus::InvalidArguments, unnamed.status());
}

TEST(RobotStudioTest, ASceneStructureEditKeepsThePosedDevice)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    const std::filesystem::path asset   = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-structure-pose.rsdev";
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    auto read = robotstudio::kit::readDeviceFile(package);
    ASSERT_NE(nullptr, read.device.get()) << read.reason.as_std_str();

    auto  cell   = std::make_shared<vn::robotics::workcell::Workcell>();
    auto* device = cell->addObject(std::move(read.device));
    ASSERT_NE(nullptr, device);
    ASSERT_TRUE(robotstudio::kit::addRigidObject(*cell, std::make_unique<vn::robotics::workcell::RigidObject>(vn::String(u8"table"))).ok);

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerSceneCommands(*commands);

    auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(device);
    ASSERT_NE(nullptr, motion);

    vn::robotics::kinematics::Q q = motion->lowerBounds();
    ASSERT_FALSE(q.empty());
    for (std::size_t joint = 0; joint < q.size(); ++joint) {
        q[joint] = motion->lowerBounds()[joint] + 0.37 * (motion->upperBounds()[joint] - motion->lowerBounds()[joint]);
    }
    ASSERT_TRUE(document->applyJointValues(*motion, q, robotstudio::JointWrite::Commit).ok);

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    // Removing another object changes no joint, but the state is rebuilt on the world frame; the surviving device must
    // keep what it was posed at (P10).
    const auto removed = commands->executeCommandAndWait(
      vn::String(u8"remove_object"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"object"), vn::appfw::CommandValue(vn::String(u8"table")) } }), target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, removed.status()) << removed.message().as_std_str();
    EXPECT_EQ(nullptr, cell->findObject(vn::String(u8"table")));

    const vn::robotics::kinematics::Q after = motion->getQ(document->state());
    ASSERT_EQ(q.size(), after.size());
    for (std::size_t joint = 0; joint < q.size(); ++joint) {
        EXPECT_NEAR(q[joint], after[joint], 1.0e-12) << "joint " << joint << " lost its pose on a structure edit";
    }
}

TEST(RobotStudioTest, TheMaterialPanelAddsRecoloursAndRemovesThroughTheCommands)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    robotstudio::MaterialListPanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(0, panel.rowCount()) << "no current document, no rows";

    auto* document = openFixtureDevice(documents, "robotstudio-material-panel.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerMaterialCommands(*commands);

    auto* device = document->device();
    ASSERT_FALSE(device->materials().empty()) << "the fixture package carries a material library";
    ASSERT_EQ(static_cast<int>(device->materials().size()), panel.rowCount());
    const auto& first = device->materials().front();
    EXPECT_EQ(robotstudio::productText(first.name), panel.rowText(0));
    EXPECT_EQ(QString::number(robotstudio::kit::materialUseCount(*device, first.name)), panel.rowUsage(0));
    EXPECT_TRUE(panel.rowHasSwatch(0)) << "a colour material shows its colour";
    EXPECT_TRUE(panel.editable());

    // Add: the fields state a name and a colour, and the command installs one new library entry.
    const std::size_t before = device->materials().size();
    panel.setNewName(QStringLiteral("aqua"));
    panel.setColorFields(0, 255, 255, 255);
    ASSERT_TRUE(panel.addMaterial());
    ASSERT_EQ(before + 1, device->materials().size());
    EXPECT_TRUE(document->isDirty());
    const vn::robotics::workcell::DeviceMaterial* added = nullptr;
    for (const auto& entry : device->materials()) {
        if (entry.name == vn::String(u8"aqua")) {
            added = &entry;
        }
    }
    ASSERT_NE(nullptr, added);
    const auto* added_color = dynamic_cast<const vn::models::ColorMaterial*>(added->material.get());
    ASSERT_NE(nullptr, added_color);
    const vn::Colorf aqua = vn::Color(0, 255, 255, 255).toLinear();
    EXPECT_EQ(aqua.r, added_color->color().r);
    EXPECT_EQ(aqua.g, added_color->color().g);
    EXPECT_EQ(aqua.b, added_color->color().b);
    EXPECT_FALSE(panel.newName().isEmpty()) << "the next name is a fresh suggestion";
    EXPECT_NE(QStringLiteral("aqua"), panel.newName());
    int aqua_row = -1;
    for (int row = 0; row < panel.rowCount(); ++row) {
        if (panel.rowText(row) == QStringLiteral("aqua")) {
            aqua_row = row;
        }
    }
    ASSERT_GE(aqua_row, 0);
    EXPECT_TRUE(panel.rowSelected(aqua_row)) << "the command's material becomes the panel's row";

    // Apply colour: the selected entry is recoloured; its visuals follow the replacement object.
    panel.selectRow(aqua_row);
    panel.setColorFields(255, 0, 0, 255);
    ASSERT_TRUE(panel.applyColor());
    const vn::Colorf red = vn::Color(255, 0, 0, 255).toLinear();
    added = nullptr;
    for (const auto& entry : device->materials()) {
        if (entry.name == vn::String(u8"aqua")) {
            added = &entry;
        }
    }
    ASSERT_NE(nullptr, added);
    added_color = dynamic_cast<const vn::models::ColorMaterial*>(added->material.get());
    ASSERT_NE(nullptr, added_color);
    EXPECT_EQ(red.r, added_color->color().r);
    EXPECT_EQ(0.0f, added_color->color().g);

    // Remove: an unused entry leaves; a used one is refused and stays.
    panel.selectRow(aqua_row);
    ASSERT_TRUE(panel.removeSelected());
    EXPECT_EQ(before, device->materials().size());

    // The fixture's own entries are referenced by its link visuals, so the first row whose count is not zero is the one
    // the kit must refuse.
    int used_row = -1;
    for (int row = 0; row < panel.rowCount(); ++row) {
        if (panel.rowUsage(row) != QStringLiteral("0")) {
            used_row = row;
            break;
        }
    }
    ASSERT_GE(used_row, 0) << "the fixture's visuals reference its materials";
    panel.selectRow(used_row);
    EXPECT_FALSE(panel.removeSelected());
    EXPECT_EQ(before, device->materials().size()) << "a material in use is not removed";
}

TEST(RobotStudioTest, TheLinkInfoPanelAssignsAMaterialToALinkVisual)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-visual-material.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerMaterialCommands(*commands);

    auto* device = document->device();
    ASSERT_GT(device->links().size(), 2u);
    view->selectLink(device, 2);

    robotstudio::LinkInfoPanel info;
    info.follow(documents, window);
    ASSERT_GE(info.visualRowCount(), 1) << "the fixture's links carry visuals";
    EXPECT_TRUE(info.visualEditable()) << "a device document is the definition";

    const vn::String before = device->links()[2]->visuals().front().materialName();
    ASSERT_FALSE(before.empty());
    EXPECT_EQ(robotstudio::productText(before), info.visualRowText(0, 2));

    // Choose a library entry the visual does not already draw with, so the edit has to change something.
    const vn::robotics::workcell::DeviceMaterial* target = nullptr;
    for (const auto& entry : device->materials()) {
        if (entry.name != before && entry.material != nullptr) {
            target = &entry;
            break;
        }
    }
    ASSERT_NE(nullptr, target) << "the fixture library carries more than one entry";
    const vn::String               target_name   = target->name;
    const vn::models::Material* const target_object = target->material.get();

    info.selectVisualRow(0);
    info.setVisualMaterialChoice(robotstudio::productText(target_name));
    ASSERT_TRUE(info.applyVisualMaterial());

    const auto& visuals = device->links()[2]->visuals();
    ASSERT_FALSE(visuals.empty());
    EXPECT_TRUE(target_name == visuals.front().materialName());
    EXPECT_EQ(target_object, visuals.front().material().get()) << "the visual resolves the entry it names";
    EXPECT_TRUE(document->isDirty());
    EXPECT_EQ(robotstudio::productText(target_name), info.visualRowText(0, 2))
      << "the row follows the installed definition";
}

TEST(RobotStudioTest, TheLinkInfoPanelCreatesAndRemovesCollisionBodies)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-collision.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerDefinitionCommands(*commands);

    auto* device = document->device();
    ASSERT_GT(device->links().size(), 2u);
    view->selectLink(device, 2);

    robotstudio::LinkInfoPanel info;
    info.follow(documents, window);
    ASSERT_TRUE(info.collisionEditable()) << "a device document is the definition";

    const int before = info.collisionRowCount();
    // Add appends the product's default geometry and selects it; the fields then edit that row, so a parameter change
    // is one install and the row follows without a Replace verb (2.34, 2.37).
    ASSERT_TRUE(info.addCollision());

    EXPECT_TRUE(document->isDirty()) << "a definition edit is content";
    ASSERT_EQ(static_cast<std::size_t>(before) + 1u, device->links()[2]->collisions().size());
    ASSERT_EQ(before + 1, info.collisionRowCount());
    EXPECT_EQ(QStringLiteral("Box"), info.collisionRowText(before, 1));
    EXPECT_EQ(QStringLiteral("100 × 100 × 100"), info.collisionRowText(before, 2))
      << "a new body starts at the product's default size";
    EXPECT_EQ(QString::number(before + 1), info.valueText("Collisions")) << "the fact row follows the installed definition";

    // The added body is the selected row, so the fields state it and every edit rewrites it in place.
    info.applyCollisionSize(120.0, 60.0, 30.0);
    info.applyCollisionPose(5.0, 0.0, -2.0, 0.0, 0.0, 90.0);
    EXPECT_EQ(QStringLiteral("120 × 60 × 30"), info.collisionRowText(before, 2));
    EXPECT_EQ(QStringLiteral("5, 0, -2"), info.collisionRowText(before, 3));
    EXPECT_EQ(QStringLiteral("0, 0, 90"), info.collisionRowText(before, 4));
    ASSERT_EQ(static_cast<std::size_t>(before) + 1u, device->links()[2]->collisions().size())
      << "a parameter edit rewrites the row instead of appending one";

    // The added body is the selected row, so Remove names what the user just created.
    info.selectCollisionRow(before);
    ASSERT_TRUE(info.removeSelectedCollision());
    EXPECT_EQ(static_cast<std::size_t>(before), device->links()[2]->collisions().size());
    EXPECT_EQ(before, info.collisionRowCount());
    EXPECT_EQ(QString::number(before), info.valueText("Collisions"));
}

TEST(RobotStudioTest, TheVisualPageAddsAndRemovesAGeometryThroughTheSameForm)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-link-info-edit.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerDefinitionCommands(*commands);

    robotstudio::LinkInfoPanel info;
    info.follow(documents, window);

    auto* device = document->device();
    ASSERT_GT(device->links().size(), 2u);
    view->selectLink(device, 2);
    ASSERT_TRUE(info.visualEditable());

    const int before = info.visualRowCount();
    // Add appends the default geometry and selects it; the fields are that row's editor (2.34, 2.37).
    ASSERT_TRUE(info.addVisual()) << "the Visual page adds a new geometry the way the Collision page does";
    EXPECT_TRUE(document->isDirty());
    ASSERT_EQ(static_cast<std::size_t>(before) + 1u, device->links()[2]->visuals().size());
    EXPECT_EQ(before + 1, info.visualRowCount());

    info.selectVisualRow(before);
    info.applyVisualSize(80.0, 40.0, 20.0);
    info.applyVisualPose(1.0, 2.0, 3.0, 0.0, 0.0, 90.0);
    ASSERT_EQ(static_cast<std::size_t>(before) + 1u, device->links()[2]->visuals().size())
      << "a parameter edit keeps the row count";
    const std::optional<vn::math::Vec3d> size = robotstudio::kit::geometrySize(*device->links()[2]->visuals()[before].shape());
    ASSERT_TRUE(size.has_value());
    EXPECT_NEAR(80.0, size->x, 1.0e-6);

    info.selectVisualRow(before);
    ASSERT_TRUE(info.removeSelectedVisual());
    EXPECT_EQ(static_cast<std::size_t>(before), device->links()[2]->visuals().size());
    EXPECT_EQ(before, info.visualRowCount());
}

TEST(RobotStudioTest, TheCollisionPageEditsTheSelectedRowInPlace)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kDeviceType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openFixtureDevice(documents, "robotstudio-link-info-edit.rsdev");
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerDefinitionCommands(*commands);

    robotstudio::LinkInfoPanel info;
    info.follow(documents, window);

    auto* device = document->device();
    ASSERT_GT(device->links().size(), 2u);
    view->selectLink(device, 2);
    ASSERT_TRUE(info.collisionEditable());

    const int before = info.collisionRowCount();
    ASSERT_TRUE(info.addCollision());
    ASSERT_EQ(static_cast<std::size_t>(before) + 1u, device->links()[2]->collisions().size());

    // Selecting a row states it in the fields, and a parameter edit rewrites THAT row: the list keeps its order, so the
    // index a script addresses is the row a surface lists (2.37).
    const QString size_before = info.collisionRowText(before, 2);
    info.selectCollisionRow(before);
    info.applyCollisionSize(120.0, 30.0, 10.0);

    const std::vector<vn::robotics::workcell::Collision>& bodies = device->links()[2]->collisions();
    ASSERT_EQ(static_cast<std::size_t>(before) + 1u, bodies.size()) << "a parameter edit does not append";
    const std::optional<vn::math::Vec3d> size = robotstudio::kit::geometrySize(*bodies[before].shape());
    ASSERT_TRUE(size.has_value());
    EXPECT_NEAR(120.0, size->x, 1.0e-6);
    EXPECT_NEAR(30.0, size->y, 1.0e-6);
    EXPECT_NEAR(10.0, size->z, 1.0e-6);
    EXPECT_EQ(before + 1, info.collisionRowCount());
    EXPECT_NE(size_before, info.collisionRowText(before, 2)) << "the table follows the edited geometry";

    // The kind is a property like any other: picking another one converts the row and keeps its index.
    info.applyCollisionKind(vn::String(u8"cylinder"));
    info.selectCollisionRow(before);
    const robotstudio::kit::GeometryTypeInfo* const kind =
      robotstudio::kit::geometryTypeOfShape(*device->links()[2]->collisions()[before].shape());
    ASSERT_NE(nullptr, kind);
    EXPECT_TRUE(kind->token == vn::String(u8"cylinder")) << "the row's kind follows the pick";
    EXPECT_EQ(QStringLiteral("Cylinder"), info.collisionRowText(before, 1));
    EXPECT_EQ(before + 1, info.collisionRowCount());
}

TEST(RobotStudioTest, TheCollisionCommandEditsBothDocumentTypes)
{
    // A SCENE: the same command a device uses, with the selected RIGID OBJECT as the owner.
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                               document = openWorkcellDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    registerDefinitionCommands(*commands);

    auto* object = dynamic_cast<vn::robotics::workcell::RigidObject*>(document->workcell()->findObject(vn::String(u8"part")));
    ASSERT_NE(nullptr, object);
    view->selectObject(object);

    vn::appfw::CommandTarget target;
    target.document = document;
    target.view     = view;

    // No owner argument: the picture's selection names the rigid object, which is the scene's vocabulary.
    const auto added = commands->executeCommandAndWait(
      vn::String(u8"add_collision"),
      vn::appfw::CommandArguments::fromValues(
        { { vn::String(u8"size"), vn::appfw::CommandValue(vn::math::Point3d(30.0, 30.0, 30.0)) } }),
      target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, added.status()) << added.message().as_std_str();
    EXPECT_TRUE(document->isDirty()) << "a scene body is content (2.19)";
    ASSERT_EQ(1u, object->collisions().size());

    const auto removed = commands->executeCommandAndWait(
      vn::String(u8"remove_collision"),
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"collision"), vn::appfw::CommandValue(0) } }), target);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, removed.status()) << removed.message().as_std_str();
    EXPECT_TRUE(object->collisions().empty());

    // A DEVICE is a scene object, but its link bodies belong to its definition: the scene answer refuses it with a
    // sentence instead of editing geometry the package owns.
    const robotstudio::kit::DeviceKindInfo* kind = robotstudio::kit::findDeviceKind(vn::String(u8"manipulator"));
    ASSERT_NE(nullptr, kind);
    std::unique_ptr<vn::robotics::workcell::Device> device = kind->create(vn::String(u8"robot"));
    ASSERT_NE(nullptr, device.get());
    ASSERT_NE(nullptr, document->workcell()->addObject(std::move(device)));
    document->commitChange();

    auto* robot = document->workcell()->findObject(vn::String(u8"robot"));
    ASSERT_NE(nullptr, robot);
    view->selectObject(robot);
    const auto refused = commands->executeCommandAndWait(
      vn::String(u8"add_collision"),
      vn::appfw::CommandArguments::fromValues(
        { { vn::String(u8"size"), vn::appfw::CommandValue(vn::math::Point3d(10.0, 10.0, 10.0)) } }),
      target);
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, refused.status());
    EXPECT_FALSE(refused.message().empty()) << "the refusal names what a device body is instead";
}

TEST(RobotStudioTest, TheMaterialPanelsAreReadOnlyForASceneInstance)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(nullptr, docks);
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    ASSERT_TRUE(views.registerView(kSceneType, &robotstudio::createSceneRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    const std::filesystem::path asset   = std::filesystem::path(VN_TEST_DATA_DIR) / "robots" / "irb_1600_10_145.rsdev";
    const std::filesystem::path package = std::filesystem::temp_directory_path() / "robotstudio-material-scene.rsdev";
    std::filesystem::copy_file(asset, package, std::filesystem::copy_options::overwrite_existing);

    auto read = robotstudio::kit::readDeviceFile(package);
    ASSERT_NE(nullptr, read.device.get()) << read.reason.as_std_str();

    auto  cell   = std::make_shared<vn::robotics::workcell::Workcell>();
    auto* device = dynamic_cast<vn::robotics::workcell::Device*>(cell->addObject(std::move(read.device)));
    ASSERT_NE(nullptr, device);

    auto* document = openWorkcellDocument(documents, cell, vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* view = dynamic_cast<robotstudio::SceneRenderView*>(host.currentView());
    ASSERT_NE(nullptr, view);
    view->activate();

    robotstudio::MaterialListPanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(0, panel.rowCount()) << "nothing is selected in the scene";

    view->selectObject(device);
    EXPECT_EQ(static_cast<int>(device->materials().size()), panel.rowCount());
    EXPECT_FALSE(panel.editable()) << "a scene instance owns no definition to install";
    panel.setNewName(QStringLiteral("aqua"));
    panel.setColorFields(0, 255, 255, 255);
    EXPECT_FALSE(panel.addMaterial());
    EXPECT_FALSE(document->isDirty());

    // The link information panel shows the same selected device, and its visual assignment is read-only for the same
    // reason: a scene instance has no definition to install.
    robotstudio::LinkInfoPanel info;
    info.follow(documents, window);
    ASSERT_GT(info.visualRowCount(), 0) << "the selected device's base link carries visuals";
    EXPECT_FALSE(info.visualEditable());
    info.selectVisualRow(0);
    info.setVisualMaterialChoice(robotstudio::productText(device->materials().front().name));
    EXPECT_FALSE(info.applyVisualMaterial());
    EXPECT_FALSE(document->isDirty());

    // A collision body is a definition edit like the visual assignment, so the creation form is read-only for the same
    // reason and its Add button changes nothing.
    EXPECT_FALSE(info.collisionEditable());
    const auto collisions_before = device->links().front()->collisions().size();
    info.applyCollisionSize(10.0, 10.0, 10.0);
    EXPECT_FALSE(info.addCollision());
    EXPECT_EQ(collisions_before, device->links().front()->collisions().size());
    EXPECT_FALSE(document->isDirty());
}

// THE FORM IS THE DECLARATION (2.43): a row exists only for a parameter the REQUEST names, because the console
// dispatcher asks for the one parameter a typed call still lacks - a form that asked for the name again would either
// send a second `--name` or refuse a field the call already filled (C16).
TEST(RobotStudioTest, TheInputFormPresentsOnlyTheParametersTheRequestNames)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerRobotTypes(documents));
    auto* document = dynamic_cast<robotstudio::DeviceDocument*>(documents.create(kDeviceType));
    ASSERT_NE(nullptr, document);
    ASSERT_NE(nullptr, document->device());

    robotstudio::AddLinkCommand command;
    const std::vector<vn::appfw::CommandParameterSet> declaration = command.parameterSets();
    ASSERT_EQ(1u, declaration.size());

    // What `add_link --name arm` still lacks: the joint alone.
    vn::appfw::CommandParameterSet missing;
    missing.is_default = true;
    for (const vn::appfw::CommandParameter& candidate : declaration.front().parameters) {
        if (candidate.name == vn::String(u8"joint")) {
            missing.parameters.push_back(candidate);
        }
    }
    ASSERT_EQ(1u, missing.parameters.size());

    vn::appfw::CommandInputRequest request;
    request.command         = vn::String(u8"add_link");
    request.title           = vn::String(u8"Add link");
    request.sets            = std::span<const vn::appfw::CommandParameterSet>(&missing, 1);
    request.target.document = document;

    robotstudio::ProductInputForm form(request);
    QDialog*                      root = form.impl<QDialog>();
    ASSERT_NE(nullptr, root);
    EXPECT_TRUE(root->findChildren<QLineEdit*>().isEmpty()) << "the name the call already carries is not asked again";
    EXPECT_EQ(1, root->findChildren<QComboBox*>().size()) << "only the asked parameter has a row";

    std::optional<vn::appfw::CommandArguments> answer;
    bool                                       answered = false;
    QTimer::singleShot(0, root, [root] {
        auto* box = root->findChild<QDialogButtonBox*>();
        ASSERT_NE(nullptr, box);
        box->button(QDialogButtonBox::Ok)->click();
    });
    form.askModeless([&](std::optional<vn::appfw::CommandArguments> value) {
        answer   = std::move(value);
        answered = true;
    });

    QElapsedTimer clock;
    clock.start();
    while (!answered && clock.elapsed() < 2000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(1);
    }
    ASSERT_TRUE(answered) << "OK must answer the one read";
    ASSERT_TRUE(answer.has_value());
    ASSERT_EQ(2u, answer->tokens().size()) << "only the asked parameter reaches the call";
    EXPECT_EQ(vn::String(u8"--joint"), answer->tokens()[0]);
    EXPECT_EQ(vn::String(u8"fixed"), answer->tokens()[1]);
}

// A request that names no parameter answers the empty call without showing a window, which is the same answer the
// framework's form gives an empty declaration - so a collector never parks on a form nobody filled.
TEST(RobotStudioTest, TheInputFormAnswersARequestThatNamesNothing)
{
    vn::appfw::CommandInputRequest request;
    request.command = vn::String(u8"add_link");
    request.title   = vn::String(u8"Add link");

    robotstudio::ProductInputForm             form(request);
    std::optional<vn::appfw::CommandArguments> answer;
    bool                                       answered = false;
    form.askModeless([&](std::optional<vn::appfw::CommandArguments> value) {
        answer   = std::move(value);
        answered = true;
    });

    ASSERT_TRUE(answered) << "an empty request must be answered immediately, or the collector waits forever";
    ASSERT_TRUE(answer.has_value());
    EXPECT_TRUE(answer->tokens().empty());
    EXPECT_FALSE(form.impl<QDialog>()->isVisible());
}

namespace
{

/**
 * @brief Clicks one product form's OK from the event loop and returns the answer it states.
 *
 * @details
 * - The collector runs the form modelessly, so a case has to let the event loop turn between showing the form and
 *   reading its answer; this is the same pump the cases above use, stated once for the four below.
 *
 * @param form The form to answer; borrowed, and its widgets must already state what the test wants to send.
 * @return The answer, or `std::nullopt` when OK did not answer within the pump's budget.
 */
std::optional<vn::appfw::CommandArguments> answerByClickingOk(robotstudio::ProductInputForm& form)
{
    std::optional<vn::appfw::CommandArguments> answer;
    bool                                       answered = false;
    QDialog* const                             root     = form.impl<QDialog>();

    QTimer::singleShot(0, root, [root] {
        auto* box = root->findChild<QDialogButtonBox*>();
        ASSERT_NE(nullptr, box);
        box->button(QDialogButtonBox::Ok)->click();
    });
    form.askModeless([&](std::optional<vn::appfw::CommandArguments> value) {
        answer   = std::move(value);
        answered = true;
    });

    QElapsedTimer clock;
    clock.start();
    while (!answered && clock.elapsed() < 2000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(1);
    }
    EXPECT_TRUE(answered) << "OK must answer the one read";
    return answer;
}

} // namespace

// THE DECLARATION IS THE DIALOG (2.43): the rows come from the request, the mount candidates from the OPEN WORKCELL,
// and an empty name or mount is left to the command's own rule instead of being sent as an empty value.
TEST(RobotStudioTest, TheInputFormAsksForTheFileTheNameAndTheMount)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    auto* document = openWorkcellDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);

    robotstudio::AddDeviceCommand                              command;
    const std::vector<vn::appfw::CommandParameterSet>          declaration = command.parameterSets();
    ASSERT_EQ(1u, declaration.size());

    vn::appfw::CommandInputRequest request;
    request.command         = vn::String(u8"add_device");
    request.title           = vn::String(u8"Import device");
    request.sets            = declaration;
    request.target.document = document;

    robotstudio::ProductInputForm form(request);
    QDialog* const                root = form.impl<QDialog>();
    ASSERT_NE(nullptr, root);

    // One field per asking row, in declaration order: the file, then the name. The file row carries the picker's button,
    // and the mount row lists the scene's objects under the framework's "not set" entry - an unanswered parent sends no
    // token, so the command's "empty means the world frame" rule stays the only one.
    const QList<QLineEdit*> edits = root->findChildren<QLineEdit*>();
    ASSERT_EQ(2, edits.size());
    // OK, Cancel and the file row's picker: the file row is the only other button the form builds.
    EXPECT_EQ(3, root->findChildren<QPushButton*>().size());
    auto* combo = root->findChild<QComboBox*>();
    ASSERT_NE(nullptr, combo);
    ASSERT_EQ(2, combo->count()) << "the unset entry and the scene's one object";
    EXPECT_EQ(vn::appfw::translate(u8"appfw", u8"(Not set)"), robotstudio::commandText(combo->itemText(0)));
    EXPECT_EQ(vn::String(u8"part"), robotstudio::commandText(combo->itemText(1)));
    EXPECT_EQ(0, combo->currentIndex());

    edits.at(0)->setText(QStringLiteral("/tmp/irb.rsdev"));
    edits.at(1)->setText(QStringLiteral("robot_a"));
    combo->setCurrentIndex(1);

    const std::optional<vn::appfw::CommandArguments> answer = answerByClickingOk(form);
    ASSERT_TRUE(answer.has_value());
    const std::span<const vn::String> tokens = answer->tokens();
    ASSERT_EQ(6u, tokens.size());
    EXPECT_EQ(vn::String(u8"--input"), tokens[0]);
    EXPECT_EQ(vn::String(u8"/tmp/irb.rsdev"), tokens[1]);
    EXPECT_EQ(vn::String(u8"--name"), tokens[2]);
    EXPECT_EQ(vn::String(u8"robot_a"), tokens[3]);
    EXPECT_EQ(vn::String(u8"--parent"), tokens[4]);
    EXPECT_EQ(vn::String(u8"part"), tokens[5]);
}

// A blank name and the world row send NOTHING, so the declaration's "empty uses the file's stem" and the command's
// "empty parent is the world frame" stay the only rules - the form does not restate them as empty tokens.
TEST(RobotStudioTest, TheInputFormLeavesBlankFieldsToTheCommand)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerRobotTypes(documents));
    ASSERT_TRUE(registerDocumentOpeners(documents));
    auto* document = openWorkcellDocument(documents, cellWithOnePart(u8"part"), vn::String(u8"cell"));
    ASSERT_NE(nullptr, document);

    robotstudio::AddRigidObjectCommand                 command;
    const std::vector<vn::appfw::CommandParameterSet>  declaration = command.parameterSets();
    ASSERT_EQ(1u, declaration.size());

    vn::appfw::CommandInputRequest request;
    request.command         = vn::String(u8"add_rigid_object");
    request.title           = vn::String(u8"Import rigid object");
    request.sets            = declaration;
    request.target.document = document;

    robotstudio::ProductInputForm form(request);
    QDialog* const                root = form.impl<QDialog>();
    ASSERT_NE(nullptr, root);
    const QList<QLineEdit*> edits = root->findChildren<QLineEdit*>();
    ASSERT_EQ(2, edits.size());
    edits.at(0)->setText(QStringLiteral("/tmp/part.stl"));

    const std::optional<vn::appfw::CommandArguments> answer = answerByClickingOk(form);
    ASSERT_TRUE(answer.has_value());
    const std::span<const vn::String> tokens = answer->tokens();
    ASSERT_EQ(2u, tokens.size()) << "the name and the mount keep the command's own answers";
    EXPECT_EQ(vn::String(u8"--input"), tokens[0]);
    EXPECT_EQ(vn::String(u8"/tmp/part.stl"), tokens[1]);
}

// The console dispatcher asks only for the parameters a typed call still lacks, so a request naming one field shows one
// field: a form that asked for the others again would send a second `--name` or refuse a value the call already carries.
TEST(RobotStudioTest, TheInputFormAnswersOnlyTheRowsTheRequestNames)
{
    robotstudio::AddRigidObjectCommand                command;
    const std::vector<vn::appfw::CommandParameterSet> declaration = command.parameterSets();
    ASSERT_EQ(1u, declaration.size());

    vn::appfw::CommandParameterSet missing;
    missing.is_default = true;
    for (const vn::appfw::CommandParameter& candidate : declaration.front().parameters) {
        if (candidate.name == vn::String(u8"name")) {
            missing.parameters.push_back(candidate);
        }
    }
    ASSERT_EQ(1u, missing.parameters.size());

    vn::appfw::CommandInputRequest request;
    request.command = vn::String(u8"add_rigid_object");
    request.title   = vn::String(u8"Import rigid object");
    request.sets    = std::span<const vn::appfw::CommandParameterSet>(&missing, 1);

    robotstudio::ProductInputForm form(request);
    QDialog* const                root = form.impl<QDialog>();
    ASSERT_NE(nullptr, root);
    EXPECT_TRUE(root->findChildren<QComboBox*>().isEmpty()) << "no mount row was asked for";
    // OK and Cancel alone: no file row asked for its picker.
    EXPECT_EQ(2, root->findChildren<QPushButton*>().size());
    const QList<QLineEdit*> edits = root->findChildren<QLineEdit*>();
    ASSERT_EQ(1, edits.size());
    edits.front()->setText(QStringLiteral("solo"));

    const std::optional<vn::appfw::CommandArguments> answer = answerByClickingOk(form);
    ASSERT_TRUE(answer.has_value());
    const std::span<const vn::String> tokens = answer->tokens();
    ASSERT_EQ(2u, tokens.size());
    EXPECT_EQ(vn::String(u8"--name"), tokens[0]);
    EXPECT_EQ(vn::String(u8"solo"), tokens[1]);
}

// The one check the form makes itself is a required field left blank: the form stays open instead of answering a call
// the command would refuse, and closing it is the cancellation the collector reads as "nothing was asked".
TEST(RobotStudioTest, TheInputFormKeepsARequiredNameBlankFromAnswering)
{
    robotstudio::AddCoordinateCommand                 command;
    const std::vector<vn::appfw::CommandParameterSet> declaration = command.parameterSets();
    ASSERT_EQ(1u, declaration.size());

    vn::appfw::CommandInputRequest request;
    request.command = vn::String(u8"add_coordinate");
    request.title   = vn::String(u8"Add coordinate");
    request.sets    = declaration;

    robotstudio::ProductInputForm form(request);
    QDialog* const                root = form.impl<QDialog>();
    ASSERT_NE(nullptr, root);

    std::optional<vn::appfw::CommandArguments> answer;
    bool                                       answered = false;
    form.askModeless([&](std::optional<vn::appfw::CommandArguments> value) {
        answer   = std::move(value);
        answered = true;
    });

    auto* box = root->findChild<QDialogButtonBox*>();
    ASSERT_NE(nullptr, box);
    box->button(QDialogButtonBox::Ok)->click();
    EXPECT_FALSE(answered) << "a required name left blank must not answer the read";
    EXPECT_TRUE(root->isVisible()) << "the form stays open so the field can be filled";

    root->reject();
    EXPECT_TRUE(answered) << "closing the form is the one answer a cancel gives";
    EXPECT_FALSE(answer.has_value());
}
