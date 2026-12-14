#include "SceneRenderView.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <QWidget>

#include <QVBoxLayout>

#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/raw_ptr.hpp>

#include <vine/appfw/Document.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/View3D.hpp>

#include <vine/graphics/AxesMarker.hpp>
#include <vine/graphics/CameraManipulator.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/LightRig.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/Tool.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "SceneBuild.hpp"

namespace robotstudio
{

void RobotPickTool::onActivate(vn::graphics::ToolContext& context)
{
    context_ = &context; // valid for the whole activation; this class borrows it and keeps nothing from it
}

void RobotPickTool::onDeactivate()
{
    context_ = nullptr;
}

RobotPickTool::Claim RobotPickTool::onPress(const vn::windowing::MouseEvent& event)
{
    // The left button arms one click; every other button belongs to navigation or the window.
    return event.button == vn::windowing::MouseButton::Left ? Claim::OnRelease : Claim::None;
}

void RobotPickTool::onMove(const vn::windowing::MouseEvent& event)
{
    (void)event; // no hover feedback; while a press is armed the move belongs to navigation
}

void RobotPickTool::onRelease(const vn::windowing::MouseEvent& event)
{
    if (context_ == nullptr || !on_click_) {
        return;
    }
    // Every visible layer is pickable: this view draws no overlay geometry, so there is nothing to exclude.
    on_click_(context_->picker().pick(event.x, event.y));
}

void RobotPickTool::onCancel(CancelReason reason)
{
    (void)reason; // a press changes nothing, so a cancelled gesture has nothing to undo
}

SceneRenderView::SceneRenderView(RoboticsDocument& document)
  : DocumentView(document, new QWidget())
  , document_(&document)
  , pick_tool_(std::make_unique<RobotPickTool>(
      [this](const vn::graphics::RayIntersectionResult& hit) { selectAt(hit); }))
{
    // The view's own render control fills the view's widget and lives exactly as long as the view.
    control_     = new vn::appfw::gui::RenderControl();
    auto* layout = new QVBoxLayout(impl<QWidget>());
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(control_->impl<QWidget>());

    // THE PICTURE HAS ITS HUD READOUTS: the corner orientation gizmo and the frame rate are RECIPE facts
    // (`gizmo_overlay` / `stats_overlay` - whether the area HAS them), and the style's defaults (`show_gizmo` /
    // `show_stats`) are what shows them. Stated here - construction gives a host the window before the first attach
    // (see RenderControl) - so the first frame is already drawn with both.
    vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
    recipe.gizmo_overlay                  = true;
    recipe.stats_overlay                  = true;
    (void)control_->setRecipe(recipe);

    // A content change invalidates the whole build: the subtree, the address tables and every pointer in them.
    content_connection_ = document_->changed.connect([this](vn::appfw::ContentDocument&) { onContentChanged(); });
    // A pose change does not: the same nodes move, and re-writing their transforms is the whole refresh.
    pose_connection_ = document_->poseChanged.connect([this](RoboticsDocument&) { onPoseChanged(); });
}

SceneRenderView::~SceneRenderView()
{
    // The tool is only LOANED to the input router: take it back before the view goes, while the tool, the callback
    // and the view are all still whole (a destructor never runs client code).
    if (view_ != nullptr) {
        view_->deactivateTool();
    }
}

void SceneRenderView::activate()
{
    if (view_ == nullptr) {
        buildScene();
    }
    if (view_ == nullptr || view_->scene() == nullptr || view_->scene()->root() == nullptr) {
        return; // an empty document: the control keeps its own blank
    }

    // The host picks the moment, the control maintains the session: it is created the first time the document is
    // really laid out, and a failed attempt is retried on the next activation rather than papered over with a delay.
    control_->init();
    if (!fitted_) {
        control_->fitToScreen();
        fitted_ = true;
    }
    control_->renderFrame();
}

void SceneRenderView::deactivate()
{
    // A switch is a focus loss for this picture; the scene, the camera, the selection and the visibility stay.
    if (view_ != nullptr) {
        view_->cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
    }
}

void SceneRenderView::selectObject(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object)
{
    if (object == nullptr) {
        clearSelection();
        return;
    }
    const std::size_t index = indexOf(object);
    if (index == kNoObject || build_.object_nodes[index] == nullptr) {
        clearSelection();
        return;
    }
    if (selected_ == object && selected_link_ == kNoLink && selected_visual_ == 0) {
        return;
    }
    removeHighlight();
    selected_        = object;
    selected_link_   = kNoLink;
    selected_visual_ = 0;
    applyHighlight(index);
    selectionChanged.trigger(*this);
}

void SceneRenderView::selectLink(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object, std::uint32_t link)
{
    const auto* device = dynamic_cast<const vn::robotics::workcell::Device*>(object);
    const std::size_t index = object != nullptr ? indexOf(object) : kNoObject;
    if (device == nullptr || index == kNoObject || build_.object_nodes[index] == nullptr
        || link >= device->links().size()) {
        clearSelection();
        return;
    }
    if (selected_ == object && selected_link_ == link && selected_visual_ == 0) {
        return;
    }
    removeHighlight();
    selected_        = object;
    selected_link_   = link;
    selected_visual_ = 0;
    applyHighlight(index);
    selectionChanged.trigger(*this);
}

void SceneRenderView::clearSelection()
{
    if (selected_ == nullptr) {
        return;
    }
    removeHighlight();
    selected_        = nullptr;
    selected_link_   = kNoLink;
    selected_visual_ = 0;
    selectionChanged.trigger(*this);
}

void SceneRenderView::setObjectVisible(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object, bool visible)
{
    const std::size_t index = indexOf(object);
    if (index == kNoObject || build_.object_nodes[index] == nullptr) {
        return;
    }
    if (visible) {
        hidden_.erase(object);
    }
    else {
        hidden_.insert(object);
    }
    build_.object_nodes[index]->setVisible(visible);
    if (control_ != nullptr) {
        control_->renderFrame();
    }
}

bool SceneRenderView::frameObject(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object)
{
    const std::size_t index = indexOf(object);
    if (view_ == nullptr || index == kNoObject || build_.object_nodes[index] == nullptr) {
        return false;
    }
    auto* manipulator = dynamic_cast<vn::graphics::OrbitCameraManipulator*>(view_->manipulator());
    if (manipulator == nullptr || !manipulator->fitToBox(build_.object_nodes[index]->boundingBox())) {
        return false;
    }
    if (control_ != nullptr) {
        control_->renderFrame();
    }
    return true;
}

bool SceneRenderView::frameSelection()
{
    return selected_ != nullptr && frameObject(selected_);
}

std::size_t SceneRenderView::objectCount() const
{
    std::size_t count = 0;
    for (const auto& node : build_.object_nodes) {
        if (node != nullptr) {
            ++count;
        }
    }
    return count;
}

bool SceneRenderView::objectBounds(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object,
                                   vn::geom::spatial::Aabbd& box) const
{
    const std::size_t index = indexOf(object);
    if (index == kNoObject || build_.object_nodes[index] == nullptr) {
        return false;
    }
    box = build_.object_nodes[index]->boundingBox();
    return box.isValid();
}

void SceneRenderView::buildScene()
{
    source_ = document_->sceneSource();

    // The scene must be the one the control's view owns: the surface created its single SceneView up front, and a tree
    // attached to a different one would never reach the screen.
    auto* control_view = control_ != nullptr ? control_->view() : nullptr;
    if (control_view == nullptr) {
        return;
    }
    view_ = vn::intrusive_ptr<vn::graphics::SceneView>(control_view);

    // Clicks come back to this view; navigation is untouched (an unclaimed press still reaches the orbit manipulator).
    view_->activateTool(pick_tool_.get());

    build_ = sceneFromSource(source_);

    // A visual that states no material gets the view's fallback (one object, shared), so a file without materials does
    // not draw as the engine's default white.
    if (build_.root != nullptr) {
        auto fallback = vn::make_intrusive<vn::graphics::Material>();
        fallback->setBaseColor(vn::Colorf(0.72f, 0.74f, 0.78f, 1.0f));
        fallback->setRoughness(0.2f);
        applyDefaultMaterials(*build_.root, fallback);
    }

    // AN EMPTY PICTURE STILL SHOWS WHERE THE DOCUMENT IS (see the class note): a new device is one base link with no
    // visuals and a new scene has no object, so there would be nothing at all to draw - and a blank area reads as a
    // failed render. The marker is decoration, not content: it is not in the leaf table, so it cannot be picked into a
    // document address, and no document is marked dirty by a frame.
    if (build_.root != nullptr && build_.leaves.empty()) {
        addRootFrame(*build_.root);
    }

    auto scene = view_->scene();
    scene->setName(document_->title());
    scene->setRoot(build_.root);
    addLighting(*scene);

    // View state is addressed by object identity, so a rebuild re-applies it to the new nodes and forgets the entries
    // whose objects are gone (an address reused by a new object must not inherit an old decision).
    for (auto it = hidden_.begin(); it != hidden_.end();) {
        const std::size_t index = indexOf(*it);
        if (index == kNoObject) {
            it = hidden_.erase(it);
            continue;
        }
        if (build_.object_nodes[index] != nullptr) {
            build_.object_nodes[index]->setVisible(false);
        }
        ++it;
    }

    if (selected_ != nullptr) {
        const std::size_t index = indexOf(selected_);
        if (index == kNoObject || build_.object_nodes[index] == nullptr) {
            selected_        = nullptr;
            selected_link_   = kNoLink;
            selected_visual_ = 0;
            selectionChanged.trigger(*this);
        }
        else {
            applyHighlight(index);
        }
    }
}

void SceneRenderView::onContentChanged()
{
    if (view_ != nullptr) {
        // The geometry the running gesture aimed at is about to be released: end the gesture, commit nothing.
        view_->cancelGesture(vn::graphics::Tool::CancelReason::ContentChanged);
        if (auto scene = view_->scene()) {
            scene->setRoot(vn::intrusive_ptr<vn::graphics::Node>{});
        }
    }
    // The old nodes die with the old tree; drop what names them (highlight records and the raw posable pointers) before
    // the new build replaces both.
    removeHighlight();
    build_ = {};

    if (view_ == nullptr) {
        return; // never shown: the next activate() reads the new content
    }
    buildScene();
    control_->renderFrame();
}

void SceneRenderView::onPoseChanged()
{
    if (view_ == nullptr || source_.state == nullptr) {
        return; // never shown: the next activate() builds from the state as it is
    }
    reposeScene(build_, *source_.state);
    control_->renderFrame();
}

void SceneRenderView::selectAt(const vn::graphics::RayIntersectionResult& hit)
{
    if (view_ == nullptr) {
        return;
    }
    if (!hit.hit || hit.geometry == nullptr) {
        clearSelection();
        control_->renderFrame();
        return;
    }
    const auto found = build_.leaves.find(hit.geometry.get());
    if (found == build_.leaves.end()) {
        clearSelection();
    }
    else {
        selectLeaf(found->second);
    }
    // A control that draws on demand still has to draw this change; the backend re-reads each draw's material every
    // frame (Material counts its own revisions), so swapping the material needs no other notification.
    control_->renderFrame();
}

void SceneRenderView::selectLeaf(const SceneBuild::LeafEntry& entry)
{
    if (entry.object >= source_.objects.size()) {
        clearSelection();
        return;
    }
    const vn::robotics::workcell::SceneObject* object = source_.objects[entry.object];
    if (object == nullptr || build_.object_nodes[entry.object] == nullptr) {
        clearSelection();
        return;
    }
    if (selected_ == object && selected_link_ == entry.link && selected_visual_ == entry.visual) {
        return;
    }
    removeHighlight();
    selected_        = object;
    selected_link_   = entry.link;
    selected_visual_ = entry.visual;
    applyHighlight(entry.object);
    selectionChanged.trigger(*this);
}

void SceneRenderView::applyHighlight(std::size_t index)
{
    if (index >= build_.object_nodes.size() || build_.object_nodes[index] == nullptr) {
        return;
    }
    highlight_ = ensureHighlightMaterial();

    std::vector<vn::graphics::Geometry*> leaves;
    collectOwnLeaves(*build_.object_nodes[index], leaves);
    highlighted_.reserve(leaves.size());
    for (vn::graphics::Geometry* leaf : leaves) {
        highlighted_.emplace_back(vn::intrusive_ptr<vn::graphics::Geometry>(leaf),
                                  vn::intrusive_ptr<vn::graphics::MaterialValues>(leaf->material()));
        leaf->setMaterial(highlight_);
    }
}

void SceneRenderView::removeHighlight()
{
    // Each leaf gets its OWN material back (not an equal copy): the material is the content's fact, the view only
    // borrowed it for the highlight.
    for (auto& [geometry, original] : highlighted_) {
        if (geometry != nullptr) {
            geometry->setMaterial(std::move(original));
        }
    }
    highlighted_.clear();
}

vn::intrusive_ptr<vn::graphics::Material> SceneRenderView::ensureHighlightMaterial()
{
    if (highlight_ == nullptr) {
        highlight_ = vn::make_intrusive<vn::graphics::Material>();
        highlight_->setBaseColor(vn::Colorf(1.0f, 0.55f, 0.12f, 1.0f));
        highlight_->setRoughness(0.333f);
    }
    return highlight_;
}

void SceneRenderView::collectOwnLeaves(const vn::graphics::Node& node, std::vector<vn::graphics::Geometry*>& out) const
{
    const auto* group = dynamic_cast<const vn::graphics::Group*>(&node);
    if (group == nullptr) {
        return;
    }
    for (const auto& child : group->children()) {
        if (child == nullptr) {
            continue;
        }
        if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(child.get())) {
            out.push_back(geometry);
        }
        else if (!isObjectNode(*child)) {
            // A transform node belongs to THIS object; another object's node stops the walk - that one is a different
            // thing to select.
            collectOwnLeaves(*child, out);
        }
    }
}

bool SceneRenderView::isObjectNode(const vn::graphics::Node& node) const
{
    for (const auto& object_node : build_.object_nodes) {
        if (object_node.get() == &node) {
            return true;
        }
    }
    return false;
}

std::size_t SceneRenderView::indexOf(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object) const
{
    if (object == nullptr) {
        return kNoObject;
    }
    for (std::size_t index = 0; index < source_.objects.size(); ++index) {
        if (source_.objects[index] == object) {
            return index;
        }
    }
    return kNoObject;
}

void SceneRenderView::addLighting(vn::graphics::Scene& scene)
{
    if (scene.hasLights()) {
        return; // the scene is this view's own, but building is retried until the control is laid out: light once
    }
    scene.addLighting(vn::graphics::LightRig::studio().castShadow());
}

void SceneRenderView::applyDefaultMaterials(vn::graphics::Node& node,
                                            const vn::intrusive_ptr<vn::graphics::Material>& shared)
{
    if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(&node)) {
        if (geometry->material() == nullptr) {
            geometry->setMaterial(shared);
        }
        return;
    }
    if (auto* group = dynamic_cast<vn::graphics::Group*>(&node)) {
        for (const auto& child : group->children()) {
            if (child != nullptr) {
                applyDefaultMaterials(*child, shared);
            }
        }
    }
}

void SceneRenderView::addRootFrame(vn::graphics::Group& root)
{
    vn::graphics::AxesStyle style;
    style.length = kRootFrameLength;
    vn::intrusive_ptr<vn::graphics::Geometry> marker = vn::graphics::makeAxesMarker(style);
    marker->setName(vn::String(kRootFrameMarkerName));
    root.addChild(std::move(marker));
}

std::unique_ptr<vn::appfw::gui::DocumentView> createSceneRenderView(vn::appfw::Document& document)
{
    auto* robot_document = dynamic_cast<RoboticsDocument*>(&document);
    if (robot_document == nullptr) {
        return nullptr;
    }
    return std::make_unique<SceneRenderView>(*robot_document);
}

} // namespace robotstudio
